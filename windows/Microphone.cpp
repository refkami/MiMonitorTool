#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincred.h>
#include <bcrypt.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include "usbmic/Bridge.h"
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <functional>
#include <utility>
#include <stdexcept>
#include "Microphone.h"
#include "MicWire.h"
#include "Config.h"

#pragma comment(lib, "Bcrypt.lib")
#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Uuid.lib")

namespace {
using namespace MicWire;
using Microsoft::WRL::ComPtr;
constexpr wchar_t reg[] = L"Software\\GProControl";
constexpr wchar_t target[] = L"GProControl/MonitorMicrophone";
constexpr wchar_t mode[] = L"MicGeneration";
constexpr wchar_t state[] = L"MicState";
constexpr wchar_t waiting[] = L"等待显示器开启麦克风或检查配对码";
constexpr wchar_t noCable[] = L"请在安装包中选择 USB 麦克风组件，安装后重启";
constexpr wchar_t outputError[] = L"无法打开虚拟音频设备，正在重试";

std::atomic<bool> sleeping{false};
std::atomic<unsigned long long> powerEpoch{0};
DWORD Generation() {
    DWORD value=0, size=sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER,reg,mode,RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS ? value : 0;
}

// Settings and tray are separate processes. Only the tray consumes the signal.
// The registry remains authoritative, including after missed notifications.
struct SettingsWake {
    HANDLE event;
    explicit SettingsWake(const wchar_t* name=L"Local\\GProControl.MicChanged.v1")
        : event(CreateEventW(nullptr,FALSE,FALSE,name)) {}
    SettingsWake(SettingsWake const&) = delete;
    SettingsWake& operator=(SettingsWake const&) = delete;
    ~SettingsWake() { if (event) CloseHandle(event); }
    void Signal() const { if (event) SetEvent(event); }
    bool Changed() const { return event && WaitForSingleObject(event,0)==WAIT_OBJECT_0; }
    void Wait(DWORD ms) const {
        if (!event || WaitForSingleObject(event,ms)==WAIT_FAILED) Sleep(250);
    }
};
SettingsWake& Wake() {
    static SettingsWake wake;
    return wake;
}

bool SetGeneration(DWORD value) {
    if (RegSetKeyValueW(HKEY_CURRENT_USER,reg,mode,REG_DWORD,&value,sizeof(value))!=ERROR_SUCCESS) return false;
    Wake().Signal();
    return true;
}

void Report(wchar_t const* message) {
    static std::wstring previous;
    if (previous == message) return;
    if (RegSetKeyValueW(HKEY_CURRENT_USER,reg,state,REG_SZ,message,
            static_cast<DWORD>((wcslen(message)+1)*sizeof(wchar_t)))==ERROR_SUCCESS)
        previous = message;
}

struct Secret {
    Key bytes{};
    ~Secret() { SecureZeroMemory(bytes.data(), bytes.size()); }
};

bool ReadSecret(std::wstring const& host, Secret& secret) {
    PCREDENTIALW cred=nullptr;
    if (!CredReadW(target,CRED_TYPE_GENERIC,0,&cred)) return false;
    bool ok=cred->UserName && host==cred->UserName && cred->CredentialBlobSize==secret.bytes.size();
    if (ok) std::memcpy(secret.bytes.data(), cred->CredentialBlob, secret.bytes.size());
    CredFree(cred);
    return ok;
}

bool PrivateHost(std::wstring const& host) {
    IN_ADDR address{};
    if (InetPtonW(AF_INET,host.c_str(),&address)!=1) return false;
    auto ip=ntohl(address.s_addr);
    return (ip>>24)==10 || (ip>>20)==0xac1 || (ip>>16)==0xc0a8;
}

bool ParseCode(std::wstring const& code, Secret& secret) {
    size_t index=0;
    for (auto ch:code) {
        if (ch==L' ' || ch==L'-') continue;
        int value=ch>=L'0' && ch<=L'9' ? ch-L'0' :
            ch>=L'a' && ch<=L'f' ? ch-L'a'+10 :
            ch>=L'A' && ch<=L'F' ? ch-L'A'+10 : -1;
        if (value<0 || index>=32) return false;
        auto& b=secret.bytes[index++/2];
        b=static_cast<Byte>(b*16+value);
    }
    if (index!=32) return false;
    return true;
}

struct Complete {};
struct SignalMeter {
    ULONGLONG start = GetTickCount64(), next = start;
    int peak = 0, overall = 0;
    unsigned frames = 0;
    std::function<void(std::wstring)> report;
    static int Db(int p) {
        return p ? static_cast<int>(std::lround(20 * std::log10(p/32768.0))) : -96;
    }
    void Push(Frame const& pcm) {
        for (size_t i=0; i<pcm.size(); i+=2) {
            short sample{};
            std::memcpy(&sample,pcm.data()+i,2);
            peak=(std::max)(peak,std::abs(static_cast<int>(sample)));
        }
        overall=(std::max)(overall,peak);
        auto now=GetTickCount64();
        if (++frames>=1000 || now-start>=10000) throw Complete{};
        if (now>=next) {
            report(L"已验证音频 · " + std::to_wstring(Db(peak)) + L" dBFS · 请说话，观察电平变化");
            peak=0;
            next=now+200;
        }
    }
};

struct Aes {
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_KEY_HANDLE key{};
    ~Aes() {
        if (key) BCryptDestroyKey(key);
        if (alg) BCryptCloseAlgorithmProvider(alg,0);
    }
    void Init(Key& secret) {
        if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_AES_ALGORITHM,nullptr,0)<0 ||
            BCryptSetProperty(alg,BCRYPT_CHAINING_MODE,(PUCHAR)BCRYPT_CHAIN_MODE_GCM,sizeof(BCRYPT_CHAIN_MODE_GCM),0)<0 ||
            BCryptGenerateSymmetricKey(alg,&key,nullptr,0,secret.data(),16,0)<0)
            throw L"系统加密服务不可用";
    }
    static void Random(Byte* dest, ULONG count) {
        if (BCryptGenRandom(nullptr,dest,count,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)
            throw L"系统随机数不可用";
    }
    static BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO Info(Byte* nonce, Context& aad, Byte* tag) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce=nonce; info.cbNonce=12;
        info.pbAuthData=aad.data(); info.cbAuthData=37;
        info.pbTag=tag; info.cbTag=16;
        return info;
    }
    void Prove(Byte* nonce, Context& aad, Byte* tag) {
        auto info=Info(nonce,aad,tag);
        ULONG written=0;
        if (BCryptEncrypt(key,nullptr,0,&info,nullptr,0,nullptr,0,&written,0)<0)
            throw L"配对验证失败";
    }
    void Open(Packet& packet, Context& aad, Frame& frame) {
        auto info=Info(packet.data(),aad,packet.data()+972);
        ULONG written=0;
        if (BCryptDecrypt(key,packet.data()+12,960,&info,nullptr,0,frame.data(),960,&written,0)<0 || written!=960)
            throw L"声音数据验证失败，已停止接收";
    }
};

struct Connection {
    SOCKET s=INVALID_SOCKET;
    DWORD generation;
    std::atomic<bool>& stop;
    ~Connection() { if (s!=INVALID_SOCKET) closesocket(s); }
    ULONGLONG nextCheck=0;
    ULONGLONG epoch=powerEpoch.load();
    GProUsb::Bridge* bridge=nullptr;
    ULONGLONG session=0;
    void Check() {
        if (stop || sleeping || epoch!=powerEpoch.load()) throw waiting;
        if(bridge && (!bridge->requested() || session!=bridge->session()))throw GProUsb::idle;
        auto now=GetTickCount64();
        if ((generation && Wake().Changed()) || now>=nextCheck) {
            if (Generation()!=generation) throw waiting;
            nextCheck=now+1000;
        }
    }
    void Connect(std::wstring const& host, unsigned short port=27895) {
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_port=htons(port);
        if (InetPtonW(AF_INET,host.c_str(),&addr.sin_addr)!=1) throw waiting;
        s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        if (s==INVALID_SOCKET) throw waiting;
        u_long nonblocking=1;
        if (ioctlsocket(s,FIONBIO,&nonblocking)!=0) throw waiting;
        if (connect(s,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))!=0) {
            if (WSAGetLastError()!=WSAEWOULDBLOCK) throw waiting;
            for (int i=0;;++i) {
                Check();
                fd_set ready,failed;
                FD_ZERO(&ready); FD_ZERO(&failed);
                FD_SET(s,&ready); FD_SET(s,&failed);
                timeval timeout{0,100000};
                int n=select(0,nullptr,&ready,&failed,&timeout);
                if (n<0 || FD_ISSET(s,&failed) || i>=18) throw waiting;
                if (n>0) break;
            }
        }
        nonblocking=0;
        DWORD timeout=1500;
        if (ioctlsocket(s,FIONBIO,&nonblocking)!=0 ||
            setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,sizeof(timeout))!=0 ||
            setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,(char*)&timeout,sizeof(timeout))!=0) throw waiting;
    }
    void Read(Byte* data, size_t bytes) {
        auto start=GetTickCount64();
        while (bytes) {
            Check();
            fd_set ready;
            FD_ZERO(&ready);
            FD_SET(s,&ready);
            timeval interval{0,100000};
            int selected=select(0,&ready,nullptr,nullptr,&interval);
            if (selected<0 || GetTickCount64()-start>2000) throw waiting;
            if (!selected) continue;
            int n=recv(s,(char*)data,static_cast<int>(bytes),0);
            if (n<=0 || GetTickCount64()-start>2000) throw waiting;
            bytes-=n; data+=n;
        }
        Check();
    }
    void Write(Byte* data, size_t bytes) {
        while (bytes) {
            Check();
            int n=send(s,(char*)data,static_cast<int>(bytes),0);
            if (n<=0) throw waiting;
            bytes-=n; data+=n;
        }
    }
};

// Never route microphone audio to default speakers, even if the cable disappears.
struct Cable {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    UINT32 capacity=0;
    bool started=false;
    ULONGLONG lastSignal=GetTickCount64();
    ~Cable() { if (started) client->Stop(); }

    void Open() {
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDeviceCollection> devices;
        UINT count=0;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&enumerator))) ||
            FAILED(enumerator->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&devices)) ||
            FAILED(devices->GetCount(&count))) throw noCable;
        for (UINT i=0;i<count;++i) {
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> props;
            if (FAILED(devices->Item(i,&device)) || FAILED(device->OpenPropertyStore(STGM_READ,&props))) continue;
            PROPVARIANT value{};
            std::wstring name;
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName,&value)) && value.vt==VT_LPWSTR && value.pwszVal)
                name=value.pwszVal;
            PropVariantClear(&value);
            if (name.find(L"CABLE Input (VB-Audio")!=0) continue;
            if (FAILED(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,
                    reinterpret_cast<void**>(client.GetAddressOf())))) throw outputError;
            break;
        }
        if (!client) throw noCable;
        WAVEFORMATEX format{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        DWORD flags=AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,800000,0,&format,nullptr)) ||
            FAILED(client->GetBufferSize(&capacity)) || capacity<480 ||
            FAILED(client->GetService(IID_PPV_ARGS(&render)))) throw outputError;
    }

    void Push(Frame const& pcm) {
        UINT32 queued=0;
        if (FAILED(client->GetCurrentPadding(&queued))) throw outputError;
        if (queued+480>capacity || queued>2400) return;
        BYTE* dest=nullptr;
        if (FAILED(render->GetBuffer(480,&dest))) throw outputError;
        int peak=0;
        for (size_t i=0;i<480;++i) {
            short sample{};
            std::memcpy(&sample,pcm.data()+2*i,2);
            peak=(std::max)(peak,std::abs(static_cast<int>(sample)));
            std::memcpy(dest+4*i,&sample,2);
            std::memcpy(dest+4*i+2,&sample,2);
        }
        if (FAILED(render->ReleaseBuffer(480,0))) throw outputError;
        if (!started && (queued+480>=1440 || queued+960>capacity)) {
            if (FAILED(client->Start())) throw outputError;
            started=true;
        }
        auto now=GetTickCount64();
        if (peak>8) lastSignal=now;
        Report(now-lastSignal>4000 ? L"麦克风已连接，当前无信号" : L"正在接收机身麦克风 · Windows 输入选 CABLE Output");
    }
};
}

bool MonitorMic::Enable(std::wstring const& hostPort, std::wstring const& code) {
    auto host=hostPort.substr(0,hostPort.find(L':'));
    if (!PrivateHost(host)) return false;
    DWORD previous=Generation();
    Secret secret;
    if (code.empty()) {
        if (!ReadSecret(host,secret)) return false;
    } else {
        if (!ParseCode(code,secret)) return false;
        CREDENTIALW cred{};
        cred.Type=CRED_TYPE_GENERIC;
        cred.TargetName=const_cast<wchar_t*>(target);
        cred.UserName=host.data();
        cred.Persist=CRED_PERSIST_LOCAL_MACHINE;
        cred.CredentialBlob=secret.bytes.data();
        cred.CredentialBlobSize=16;
        if (!CredWriteW(&cred,0)) return false;
    }
    return SetGeneration(previous == MAXDWORD ? 1 : previous+1);
}

void MonitorMic::PowerChanged(bool suspend) {
    sleeping=suspend;
    ++powerEpoch;
    Wake().Signal();
}
void MonitorMic::Disable() { SetGeneration(0); }
bool MonitorMic::Enabled() { return Generation()!=0; }
std::wstring MonitorMic::Status() {
    if (!Enabled()) return L"电脑接收已关闭";
    wchar_t buffer[200]{};
    DWORD size=sizeof(buffer);
    if (RegGetValueW(HKEY_CURRENT_USER,reg,state,RRF_RT_REG_SZ,nullptr,buffer,&size)!=ERROR_SUCCESS)
        return waiting;
    return buffer;
}

MonitorMic::Receiver::Receiver() : worker([this]{ Run(); }) {}
MonitorMic::Receiver::~Receiver() { stop=true; Wake().Signal(); worker.join(); }
void MonitorMic::Receiver::Run() {
    WSADATA ws{};
    if (WSAStartup(MAKEWORD(2,2),&ws)!=0) return;
    auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(hr)) { WSACleanup(); return; }
    DWORD retry=1500;
    while (!stop) {
        auto epoch=powerEpoch.load();
        if(sleeping){Wake().Wait(30000);continue;}
        DWORD generation=Generation();
        if (!generation) {
            retry=1500;
            Report(waiting);
            if (!stop) Wake().Wait(30000);
            continue;
        }
        auto attempt=GetTickCount64();
        try {
            auto address=Config::LanAddress().value_or(L"");
            auto host=address.substr(0,address.find(L':'));
            Secret secret;
            if (!ReadSecret(host,secret)) throw L"请为当前显示器重新配对麦克风";
            auto path=GProUsb::clientPath();
            if (!path.empty()) {
                Report(L"正在创建 USB 麦克风…");
                GProUsb::Bridge usb;
                usb.open(path,stop);
                DWORD delay=500;
                auto opened=GetTickCount64();
                while (!stop && epoch==powerEpoch.load() && generation==Generation()) {
                    if (!usb.valid() || (!usb.enumerated() && GetTickCount64()-opened>15000))
                        throw GProUsb::failed;
                    if (!usb.requested()) {
                        if (usb.enumerated()) Report(GProUsb::idle);
                        delay=500;
                        usb.waitUntilNeeded(Wake().event,usb.enumerated()?5000:500);
                        continue;
                    }
                    struct Sink {
                        GProUsb::Bridge& usb;
                        ULONGLONG id;
                        unsigned quiet=0;
                        void Push(Frame const& frame) {
                            usb.Push(frame,id);
                            bool signal=false;
                            for(size_t i=0;i<frame.size();i+=2){
                                short sample;
                                std::memcpy(&sample,frame.data()+i,2);
                                if(std::abs(int(sample))>=32){signal=true;break;}
                            }
                            quiet=signal?0:(std::min)(quiet+1,150u);
                            if(quiet==0)Report(GProUsb::live);
                            else if(quiet==150)Report(L"已收帧但近乎静音，请检查电视麦克风开关并重新自检");
                        }
                    } sink{usb,usb.session()};
                    auto begin=GetTickCount64();
                    try {
                        Aes session;
                        session.Init(secret.bytes);
                        Connection tcp{INVALID_SOCKET,generation,stop};
                        tcp.bridge=&usb;
                        tcp.session=sink.id;
                        tcp.epoch=epoch;
                        tcp.Check();
                        tcp.Connect(host);
                        if (usb.requested()) MicWire::Stream(tcp,session,sink);
                    } catch (wchar_t const* error) { Report(error); }
                    usb.clear();
                    if (stop || epoch!=powerEpoch.load() || generation!=Generation()) break;
                    if (!usb.requested() || sink.id!=usb.session()) continue;
                    if (GetTickCount64()-begin>10000) delay=500;
                    Wake().Wait(delay);
                    delay=(std::min)(4000UL,delay*2);
                }
                continue;
            }
            Cable cable;
            cable.Open();
            Aes aes;
            aes.Init(secret.bytes);
            Connection tcp{INVALID_SOCKET,generation,stop};
            tcp.epoch=epoch;
            tcp.Check();
            tcp.Connect(host);
            MicWire::Stream(tcp,aes,cable);
        } catch (wchar_t const* error) { Report(error); }
          catch (...) { Report(waiting); }
        if (stop) break;
        if (epoch!=powerEpoch.load() || Generation()!=generation) { retry=1500; continue; }
        if (GetTickCount64()-attempt>=15000) retry=1500;
        Wake().Wait(retry);
        retry=(std::min)(retry*2,12000UL);
    }
    CoUninitialize();
    WSACleanup();
}

// The probe runs in the settings process only. It never writes credentials,
// enables the tray receiver, opens a playback device, or stores samples.
void MonitorMic::Probe::Set(std::wstring value) {
    std::lock_guard<std::mutex> guard(lock);
    result=std::move(value);
}
std::wstring MonitorMic::Probe::Status() {
    std::lock_guard<std::mutex> guard(lock);
    return result;
}
void MonitorMic::Probe::Start(std::wstring address,std::wstring code) {
    if (active) return;
    if (worker.joinable()) worker.join();
    cancelled=false;
    active=true;
    Set(L"正在验证麦克风连接…");
    worker=std::thread([this,address=std::move(address),code=std::move(code)]() mutable {
        Run(std::move(address),std::move(code));
        active=false;
    });
}
void MonitorMic::Probe::Cancel() {
    cancelled=true;
    if (worker.joinable()) worker.join();
    Set(L"");
}
MonitorMic::Probe::~Probe() { Cancel(); }
void MonitorMic::Probe::Run(std::wstring address, std::wstring code) {
    WSADATA ws{};
    if (WSAStartup(MAKEWORD(2,2),&ws)!=0) { Set(L"网络组件不可用"); return; }
    SignalMeter meter;
    try {
        if (Generation()) throw L"请先停止持续接收，再进行测试";
        auto host=address.substr(0,address.find(L':'));
        if (!PrivateHost(host)) throw L"请填写显示器的局域网 IPv4 地址";
        Secret secret;
        bool valid=code.empty()?ReadSecret(host,secret):ParseCode(code,secret);
        if (!code.empty()) SecureZeroMemory(code.data(),code.size()*sizeof(wchar_t));
        if (!valid) throw L"请输入独立麦克风配对码";
        Aes aes;
        aes.Init(secret.bytes);
        Connection tcp{INVALID_SOCKET,0,cancelled};
        tcp.Connect(host);
        meter.start=meter.next=GetTickCount64();
        meter.report=[this](std::wstring text){ Set(std::move(text)); };
        MicWire::Stream(tcp,aes,meter);
    } catch (Complete const&) {
        Set(L"已停止测试 · " + std::to_wstring(meter.frames) + L" 帧 · 峰值 " +
            std::to_wstring(SignalMeter::Db(meter.overall)) + L" dBFS" +
            (meter.overall < 32 ? L" · 近乎静音，请检查显示器" : L" · 已收到信号"));
    } catch (wchar_t const* e) {
        Set(meter.frames ? L"测试中断 · 已收 " + std::to_wstring(meter.frames) + L" 帧" :
            std::wstring(L"未收到音频 · ") + e + L"，请查看显示器状态");
    } catch (...) { Set(L"测试失败，已断开"); }
    WSACleanup();
}

// Only fixed labels leave this function. Never append a device name, credential,
// address, registry string, log line or raw exception to a diagnostic report.
std::wstring MonitorMic::Diagnostic(bool online)
{
    auto address=Config::LanAddress().value_or(L"");
    auto host=address.substr(0,address.find(L':'));
    bool configured=PrivateHost(host);
    Secret secret;
    bool paired=configured && ReadSecret(host,secret);
    bool usb=!GProUsb::clientPath().empty();
    bool enabled=Enabled();
    auto status=Status();
    auto blocked=[](HKEY hive,const wchar_t* suffix){
        auto key=std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone")+suffix;
        wchar_t value[32]{};
        DWORD size=sizeof(value);
        return RegGetValueW(hive,key.c_str(),L"Value",RRF_RT_REG_SZ,nullptr,value,&size)==ERROR_SUCCESS &&
            !_wcsicmp(value,L"Deny");
    };
    bool denied=blocked(HKEY_LOCAL_MACHINE,L"") || blocked(HKEY_CURRENT_USER,L"") ||
                blocked(HKEY_CURRENT_USER,L"\\NonPackaged");
    bool found=false,scanned=false;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> devices;
    UINT count=0;
    if(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&enumerator))) &&
       SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&devices)) &&
       SUCCEEDED(devices->GetCount(&count))){
        scanned=true;
        for(UINT i=0;i<count && !found;i++){
            ComPtr<IMMDevice> d;
            ComPtr<IPropertyStore> props;
            if(FAILED(devices->Item(i,&d)) || FAILED(d->OpenPropertyStore(STGM_READ,&props)))continue;
            PROPVARIANT v{};
            if(SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName,&v)) && v.vt==VT_LPWSTR && v.pwszVal)
                found=wcsstr(v.pwszVal,L"Redmi G Pro 27U Microphone")!=nullptr;
            PropVariantClear(&v);
        }
    }
    std::wstring report=L"控制连接 ";
    report+=online?L"在线":L"离线";
    report+=configured?L" · 已设局域网地址":L" · 未设有效地址";
    report+=paired?L" · 已存配对凭据":L" · 未存配对凭据";
    report+=usb?L"\r\nUSBip 程序已检测":L"\r\n未检测到 USBip 程序";
    report+=!scanned?L" · 无法枚举录音设备":found?L" · 已识别显示器输入":L" · 未检测到显示器输入";
    report+=denied?L"\r\n系统麦克风权限存在拒绝项":L"\r\n未发现明确拒绝项，仍需核对录音应用权限";
    report+=!enabled?L" · 接收关闭":status==GProUsb::live?L" · 正在接收":status==GProUsb::idle?L" · 等待应用录音":L" · 接收未就绪";
    report+=L"\r\n";
    if(!configured)report+=L"D01 保存显示器局域网地址。";
    else if(!paired)report+=L"D02 使用电视端的独立配对码连接。";
    else if(!usb)report+=L"D03 如需 USB 输入，安装时勾选 USB microphone。";
    else if(!enabled)report+=L"D04 请点连接麦克风，停止时设备会移除。";
    else if(denied)report+=L"D05 检查 Windows 隐私设置中的麦克风访问权限。";
    else if(!found)report+=L"D06 等候设备创建，仍不可见请检查 USBip 并重启。";
    else if(status==GProUsb::live)report+=L"D07 已收到音频帧，使用系统录音机验证声音。";
    else if(status==GProUsb::idle)report+=L"D08 请在录音机选择 Redmi G Pro 27U Microphone。";
    else report+=L"D09 检查电视端共享和配对，停止接收后可单独测试传输。";
    return report;
}

// Exercise the actual Windows capture endpoint on demand. Never open a fallback
// input and never monitor the microphone through speakers while capturing.
#include <mmsystem.h>
#pragma comment(lib,"Winmm.lib")
void MonitorMic::Probe::Listen() {
    if(active) return;
    if(worker.joinable()) worker.join();
    cancelled=false;
    active=true;
    Set(L"正在打开 Redmi USB 录音设备…");
    worker=std::thread([this] {
        HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try {
            if(FAILED(init)) throw L"R01 无法启动 Windows 音频服务";
            RecordAndPlay();
        } catch(wchar_t const* error) { Set(error); }
          catch(...) { Set(L"R09 录音测试中断"); }
        if(SUCCEEDED(init)) CoUninitialize();
        active=false;
    });
}

void MonitorMic::Probe::RecordAndPlay() {
    auto generation=Generation();
    if(!generation) throw L"请先连接麦克风";
    auto stopped=[&]{return cancelled || generation!=Generation();};
    WAVEFORMATEX fmt{WAVE_FORMAT_PCM,1,48000,96000,2,16,0};
    std::vector<short> pcm(48000*5);
    struct Erase {
        std::vector<short>& samples;
        ~Erase(){SecureZeroMemory(samples.data(),samples.size()*sizeof(short));}
    } erase{pcm};
    size_t used=0;
    int peak=0;
    std::wstring upstream;
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDeviceCollection> devices;
        ComPtr<IAudioClient> input;
        UINT count=0;
        if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&enumerator))) ||
           FAILED(enumerator->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&devices)) ||
           FAILED(devices->GetCount(&count))) throw L"R01 无法获取录音设备";
        for(UINT i=0;i<count;i++){
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> props;
            if(FAILED(devices->Item(i,&device)) || FAILED(device->OpenPropertyStore(STGM_READ,&props)))continue;
            PROPVARIANT v{};
            bool match=SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName,&v)) &&
                v.vt==VT_LPWSTR && v.pwszVal && wcsstr(v.pwszVal,L"Redmi G Pro 27U Microphone");
            PropVariantClear(&v);
            if(!match)continue;
            if(input) throw L"R02 检测到多个显示器输入，请先退出重复运行的程序";
            if(FAILED(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,
                reinterpret_cast<void**>(input.GetAddressOf()))))throw L"R03 无法打开显示器输入，请检查麦克风权限";
        }
        if(!input)throw L"R02 未找到 Redmi USB 输入，请等设备就绪并检查 USBip";
        auto hr=input->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,1000000,0,&fmt,nullptr);
        if(hr==E_ACCESSDENIED)throw L"R03 请在 Windows 隐私设置允许桌面应用使用麦克风";
        ComPtr<IAudioCaptureClient> reader;
        if(FAILED(hr) || FAILED(input->GetService(IID_PPV_ARGS(&reader))) || stopped() || FAILED(input->Start()))
            throw L"R04 无法启动录音，请关闭独占麦克风的应用后重试";
        Set(L"正在录制 5 秒，请说话，随后自动回放");
        auto deadline=GetTickCount64()+7000;
        while(used<pcm.size() && GetTickCount64()<deadline && !stopped()){
            BYTE* data=nullptr;
            UINT32 n=0;
            DWORD flags=0;
            hr=reader->GetBuffer(&data,&n,&flags,nullptr,nullptr);
            if(hr==AUDCLNT_S_BUFFER_EMPTY){Sleep(10);continue;}
            if(FAILED(hr))throw L"R05 录音设备已断开";
            auto take=(std::min)(size_t(n),pcm.size()-used);
            if(data && !(flags&AUDCLNT_BUFFERFLAGS_SILENT))
                std::memcpy(pcm.data()+used,data,take*sizeof(short));
            if(FAILED(reader->ReleaseBuffer(n)))throw L"R05 录音设备已断开";
            for(size_t k=0;k<take;k++)peak=(std::max)(peak,std::abs(int(pcm[used+k])));
            used+=take;
        }
        upstream=MonitorMic::Status();
        input->Stop();
    }
    if(stopped())return;
    if(used!=pcm.size())throw L"R05 Windows 未交付完整录音，请重新连接";
    if(peak<32){
        if(upstream==GProUsb::live)throw L"R06 电脑收到信号，但 Windows 输入静音，请检查输入音量及静音开关";
        Set(L"R07 Windows 录音近乎静音 · "+upstream);
        return;
    }
    Set(L"正在用默认播放设备回放 · 峰值 "+std::to_wstring(SignalMeter::Db(peak))+L" dBFS");
    HWAVEOUT out{};
    WAVEHDR header{};
    header.lpData=reinterpret_cast<char*>(pcm.data());
    header.dwBufferLength=DWORD(used*sizeof(short));
    constexpr auto error=L"R08 录音有信号，无法回放，请检查默认播放设备";
    if(waveOutOpen(&out,WAVE_MAPPER,&fmt,0,0,CALLBACK_NULL))throw error;
    bool prepared=!waveOutPrepareHeader(out,&header,sizeof(header));
    bool ok=prepared && !waveOutWrite(out,&header,sizeof(header));
    auto deadline=GetTickCount64()+7000;
    while(ok && !(header.dwFlags&WHDR_DONE) && !stopped() && GetTickCount64()<deadline) Sleep(20);
    ok=ok && (header.dwFlags&WHDR_DONE);
    waveOutReset(out);
    if(prepared)waveOutUnprepareHeader(out,&header,sizeof(header));
    waveOutClose(out);
    if(!ok)throw error;
    Set(L"已回放 Windows 录音 · 峰值 "+std::to_wstring(SignalMeter::Db(peak))+L" dBFS · 未保存");
}
