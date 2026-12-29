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
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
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
constexpr wchar_t noCable[] = L"未发现 VB-CABLE，未连接麦克风";
constexpr wchar_t outputError[] = L"无法打开虚拟音频设备，正在重试";

DWORD Generation() {
    DWORD value=0, size=sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER,reg,mode,RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS ? value : 0;
}

bool SetGeneration(DWORD value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER,reg,mode,REG_DWORD,&value,sizeof(value))==ERROR_SUCCESS;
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
    void Check() const {
        if (stop || Generation()!=generation) throw waiting;
    }
    void Connect(std::wstring const& host) {
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_port=htons(27895);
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
    IN_ADDR address{};
    if (InetPtonW(AF_INET,host.c_str(),&address)!=1) return false;
    auto ip=ntohl(address.s_addr);
    if ((ip>>24)!=10 && (ip>>20)!=0xac1 && (ip>>16)!=0xc0a8) return false;
    DWORD previous=Generation();
    Secret secret;
    if (code.empty()) {
        if (!ReadSecret(host,secret)) return false;
    } else {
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
MonitorMic::Receiver::~Receiver() { stop=true; worker.join(); }
void MonitorMic::Receiver::Run() {
    WSADATA ws{};
    if (WSAStartup(MAKEWORD(2,2),&ws)!=0) return;
    auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(hr)) { WSACleanup(); return; }
    while (!stop) {
        DWORD generation=Generation();
        if (!generation) { Report(waiting); Sleep(250); continue; }
        try {
            auto address=Config::LanAddress().value_or(L"");
            auto host=address.substr(0,address.find(L':'));
            Secret secret;
            if (!ReadSecret(host,secret)) throw L"请为当前显示器重新配对麦克风";
            Cable cable;
            cable.Open();
            Aes aes;
            aes.Init(secret.bytes);
            Connection tcp{INVALID_SOCKET,generation,stop};
            tcp.Connect(host);
            MicWire::Stream(tcp,aes,cable);
        } catch (wchar_t const* error) { Report(error); }
          catch (...) { Report(waiting); }
        for (int i=0;i<15 && !stop && Generation()==generation;++i) Sleep(100);
    }
    CoUninitialize();
    WSACleanup();
}
