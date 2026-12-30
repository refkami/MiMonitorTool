#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdio>
#include "AudioDevice.h"
#pragma comment(lib,"Ws2_32.lib")
#pragma comment(lib,"Iphlpapi.lib")
#pragma comment(lib,"Shell32.lib")
#pragma comment(lib,"Ole32.lib")
#pragma comment(lib,"Bcrypt.lib")

namespace GProUsb {
using Clock=std::chrono::steady_clock;
constexpr wchar_t failed[]=L"USB 麦克风未就绪，请检查 USBip 组件并重启系统";
constexpr wchar_t idle[]=L"麦克风已就绪 · 在录音应用里选择 Redmi G Pro 27U Microphone";
constexpr wchar_t live[]=L"正在接收显示器麦克风 · USB 音频";
inline std::wstring clientPath() {
    wchar_t pf[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr,CSIDL_PROGRAM_FILES,nullptr,SHGFP_TYPE_CURRENT,pf))) return {};
    auto path=std::wstring(pf)+L"\\USBip\\usbip.exe";
    return GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES?std::wstring{}:path;
}
struct Sock {
    SOCKET s=INVALID_SOCKET;
    void close(){if (s!=INVALID_SOCKET) closesocket(s);s=INVALID_SOCKET;}
    ~Sock(){close();}
};
struct Child {
    PROCESS_INFORMATION pi{};
    ~Child(){if(pi.hThread) CloseHandle(pi.hThread);if(pi.hProcess) CloseHandle(pi.hProcess);}
};
// The default Windows sleep quantum can exceed a 10 ms audio request.
// Keep timing local to the streaming thread, without changing system timer resolution.
class PacketTimer {
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                        TIMER_MODIFY_STATE|SYNCHRONIZE);
public:
    PacketTimer() { if(!timer)throw failed; }
    PacketTimer(const PacketTimer&)=delete;
    PacketTimer& operator=(const PacketTimer&)=delete;
    ~PacketTimer(){ CloseHandle(timer); }
    void wait(Clock::time_point deadline) {
        auto ticks=std::chrono::duration_cast<std::chrono::duration<long long,std::ratio<1,10000000>>>(deadline-Clock::now()).count();
        if(ticks<=0)return;
        LARGE_INTEGER relative{};
        relative.QuadPart=-ticks;
        if(!SetWaitableTimer(timer,&relative,0,nullptr,nullptr,FALSE) ||
           WaitForSingleObject(timer,1500)!=WAIT_OBJECT_0)throw failed;
    }
};
class Bridge {
#ifdef GPRO_USB_TEST
    friend struct Probe;
#endif
    Sock client;
    std::atomic<bool> done{false},dead{false},ready{false};
    std::atomic<ULONGLONG> last{0}, streamId{0};
    HANDLE activity=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    void signal(){ if(activity)SetEvent(activity); }
    void endStream(){
        if(last.exchange(0))++streamId;
        queue.clear();
    }
    std::thread worker;
    Queue queue;
    std::string bus;
    static bool trusted(const sockaddr_in& addr,USHORT port,DWORD cli) {
        // Only accept the reverse TCP row for a kernel/USBip-owned local connection.
        DWORD bytes=0;
        GetExtendedTcpTable(nullptr,&bytes,FALSE,AF_INET,TCP_TABLE_OWNER_PID_CONNECTIONS,0);
        if(!bytes) return false;
        Bytes buf(bytes);
        if(GetExtendedTcpTable(buf.data(),&bytes,FALSE,AF_INET,TCP_TABLE_OWNER_PID_CONNECTIONS,0))return false;
        auto t=reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(buf.data());
        for(DWORD i=0;i<t->dwNumEntries;i++){
            auto& r=t->table[i];
            if(r.dwLocalAddr==htonl(INADDR_LOOPBACK) && r.dwRemoteAddr==htonl(INADDR_LOOPBACK)
                && r.dwLocalPort==addr.sin_port && r.dwRemotePort==port) {
#ifdef GPRO_USB_TEST
                std::printf("USB client PID %lu, helper %lu\n",r.dwOwningPid,cli);
#endif
                return r.dwOwningPid==4 || r.dwOwningPid==cli;
            }
        }
        return false;
    }
    void transfer(B* p,size_t n,bool write=false,bool idle=false) {
        auto headerStart=idle?p:nullptr;
        while(n){
            if(done) throw failed;
            // shutdown alone may leave an already blocked Windows recv pending.
            // Poll only the idle header. Bound partial reads/writes separately.
            if(!write && n==48 && p==headerStart){
                fd_set fds;FD_ZERO(&fds);FD_SET(client.s,&fds);
                timeval timeout{0,350000};
                int active=select(0,&fds,nullptr,nullptr,&timeout);
                if(active<0)throw failed;
                if(!active)continue;
            }
            int count=write?send(client.s,reinterpret_cast<char*>(p),int(n),0):
                            recv(client.s,reinterpret_cast<char*>(p),int(n),0);
            if(count<=0)throw failed;
            p+=count;n-=count;
        }
    }
    void boundIO() {
        DWORD timeout=1500;
        for(int opt : {SO_RCVTIMEO,SO_SNDTIMEO})
            if(setsockopt(client.s,SOL_SOCKET,opt,reinterpret_cast<char*>(&timeout),sizeof(timeout)))throw failed;
    }
    void serve() {
        B req[40]{};
        transfer(req,40);
        if(get(req)!=0x01118003 || get(req+4) || std::memcmp(req+8,bus.c_str(),bus.size()+1)) throw failed;
        auto reply=imported(bus);
        transfer(reply.data(),reply.size(),true);
        Device dev;
        PacketTimer timer;
        auto due=Clock::now();
        Bytes msg,payload,iso;
        while(!done){
            B h[48]{};
            transfer(h,48,false,true);
            U cmd=get(h),dir=get(h+12),ep=get(h+16),size=get(h+24),count=get(h+32);
            msg.assign(48,0);
            put(msg.data(),cmd==2?4:3);put(msg.data()+4,get(h+4));
            if(cmd==2){transfer(msg.data(),48,true);continue;}
            if(cmd!=1 || dir>1 || size>131072 || (count!=0xffffffff && count>1024))throw failed;
            if(!dir && size){payload.resize(size);transfer(payload.data(),size);}
            if(ep==0 && (count==0xffffffff || !count)){
                bool ok=dev.control(h+40,payload);
#ifdef GPRO_USB_TEST
                std::printf("ctl %02x/%02x val %04x idx %04x length %u ok %d\n",h[40],h[41],le(h+42),le(h+44),size,int(ok));
#endif
                if(!ok)put(msg.data()+20,U(-32));
                else {
                    if(dir)msg.insert(msg.end(),payload.begin(),payload.begin()+(std::min)(size_t(size),payload.size()));
                    put(msg.data()+24,dir?U(msg.size()-48):size);
                }
                put(msg.data()+32,0xffffffff);
                if(!dev.alt)endStream();
                if(ok && h[41]==6 && h[43]==2 && size>=payload.size() && payload.size()>9 && !ready.exchange(true))signal();
            } else if(ep==1 && dir && count && count<=1024){
                iso.resize(count*16);transfer(iso.data(),iso.size());
                U actual=0;
                for(U i=0;i<count;i++){
                    B* d=iso.data()+16*i;
                    U off=get(d),len=get(d+4);
                    if(off>size || len>size-off || len!=96 || off!=actual) throw failed;
                    put(d+8,len);put(d+12,0);actual+=len;
                }
                auto now=Clock::now();
                if(now>due+std::chrono::milliseconds(10))due=now;
                due+=std::chrono::milliseconds(count);
                // No capture for late transfers following SET_INTERFACE(0).
                if(dev.alt){
                    auto tick=GetTickCount64();
                    auto previous=last.load();
                    if(!previous || tick-previous>=250){
                        endStream();
                        last=tick;
                        signal();
                    } else last=tick;
                }
                timer.wait(due);
                put(msg.data()+24,actual);put(msg.data()+28,get(h+28));put(msg.data()+32,count);
                msg.resize(48+actual);
                queue.pull(msg.data()+48,actual);
                msg.insert(msg.end(),iso.begin(),iso.end());
            } else throw failed;
            transfer(msg.data(),msg.size(),true);
        }
    }
public:
    ~Bridge(){
        done=true;
        if(client.s!=INVALID_SOCKET)shutdown(client.s,SD_BOTH);
        if(worker.joinable())worker.join();
        if(activity)CloseHandle(activity);
        queue.clear();
    }
    void open(const std::wstring& path,std::atomic<bool>& stop) {
        Sock listener;
        listener.s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        BOOL one=TRUE;
        sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int len=sizeof(addr);
        if(setsockopt(listener.s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&one),sizeof(one)) ||
           bind(listener.s,reinterpret_cast<sockaddr*>(&addr),len) || listen(listener.s,1) ||
           getsockname(listener.s,reinterpret_cast<sockaddr*>(&addr),&len))throw failed;
        B random[12]{};
        if(BCryptGenRandom(nullptr,random,sizeof(random),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)throw failed;
        const char* hex="0123456789abcdef";
        bus="1-";
        for(auto v:random){bus+=hex[v>>4];bus+=hex[v&15];}
        auto args=L"\""+path+L"\" --tcp-port "+std::to_wstring(ntohs(addr.sin_port))+
            L" attach --once -r 127.0.0.1 -b "+std::wstring(bus.begin(),bus.end());
        STARTUPINFOW startup{};startup.cb=sizeof(startup);
        Child helper;
        auto dir=path.substr(0,path.find_last_of(L'\\'));
        if(!CreateProcessW(path.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                          dir.c_str(),&startup,&helper.pi))throw failed;
        for(int i=0;i<80 && !stop;i++){
            fd_set fds;FD_ZERO(&fds);FD_SET(listener.s,&fds);
            timeval tv{0,100000};
            int n=select(0,&fds,nullptr,nullptr,&tv);
            if(n<0)throw failed;
            if(!n){
                if(WaitForSingleObject(helper.pi.hProcess,0)==WAIT_OBJECT_0)throw failed;
                continue;
            }
            sockaddr_in peer{};len=sizeof(peer);
            client.s=accept(listener.s,reinterpret_cast<sockaddr*>(&peer),&len);
            if(client.s==INVALID_SOCKET || !trusted(peer,addr.sin_port,helper.pi.dwProcessId))throw failed;
            break;
        }
        if(client.s==INVALID_SOCKET)throw failed;
        listener.close();
        setsockopt(client.s,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<char*>(&one),sizeof(one));
        boundIO();
        worker=std::thread([this]{
            try { serve(); } catch(...){}
            dead=true;signal();
            shutdown(client.s,SD_BOTH);
        });
    }
    void waitUntilNeeded(HANDLE settings,DWORD timeout) const {
        HANDLE handles[]={activity,settings};
        if(!activity || !settings || WaitForMultipleObjects(2,handles,FALSE,timeout)==WAIT_FAILED)Sleep(100);
    }
    ULONGLONG session() const {return streamId.load();}
    bool valid() const {return !dead;}
    bool enumerated() const {return ready;}
    bool requested() const {auto tick=last.load();return !dead && tick && GetTickCount64()-tick<250;}
    void Push(const std::array<B,960>& f){Push(f,session());}
    void Push(const std::array<B,960>& f, ULONGLONG id){
        if(dead)throw failed;
        if(!queue.pushIf(f,[&]{return requested() && id==session();}))throw idle;
    }
    void clear(){queue.clear();}
};
}
