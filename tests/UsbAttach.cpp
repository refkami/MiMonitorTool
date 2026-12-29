#define NOMINMAX
#define GPRO_USB_TEST
#include "../windows/usbmic/Bridge.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
#define CHECK_AUDIO(call) do { HRESULT hr=(call); if(FAILED(hr)){printf("%s HRESULT %08lx\n",#call,hr);return false;} }while(0)
static bool verify(GProUsb::Bridge& b,bool exclusive) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> devices;
    ComPtr<IAudioClient> client;
    CHECK_AUDIO(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&enumerator)));
    CHECK_AUDIO(enumerator->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&devices));
    UINT count=0;
    CHECK_AUDIO(devices->GetCount(&count));
    for(UINT i=0;i<count;i++){
        ComPtr<IMMDevice> d;
        ComPtr<IPropertyStore> props;
        CHECK_AUDIO(devices->Item(i,&d));
        CHECK_AUDIO(d->OpenPropertyStore(STGM_READ,&props));
        PROPVARIANT v{};
        CHECK_AUDIO(props->GetValue(PKEY_Device_FriendlyName,&v));
        bool found=v.vt==VT_LPWSTR && wcsstr(v.pwszVal,L"Redmi G Pro 27U");
        PropVariantClear(&v);
        if(!found)continue;
        CHECK_AUDIO(d->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(client.GetAddressOf())));
        break;
    }
    if(!client)return false;
    WAVEFORMATEX fmt{WAVE_FORMAT_PCM,1,48000,96000,2,16,0};
    WAVEFORMATEX* mix=nullptr;
    auto mixResult=client->GetMixFormat(&mix);
    printf("exclusive %d mix %08lx: %d Hz %d channels %d bits\n",int(exclusive),mixResult,mix?mix->nSamplesPerSec:0,mix?mix->nChannels:0,mix?mix->wBitsPerSample:0);
    CoTaskMemFree(mix);
    CHECK_AUDIO(client->Initialize(exclusive?AUDCLNT_SHAREMODE_EXCLUSIVE:AUDCLNT_SHAREMODE_SHARED,
        exclusive?0:AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,1000000,exclusive?100000:0,&fmt,nullptr));
    ComPtr<IAudioCaptureClient> stream;
    CHECK_AUDIO(client->GetService(IID_PPV_ARGS(&stream)));
    std::array<unsigned char,960> source{};
    for (size_t i=0;i<480;++i)source[2*i+1]=(i%48<24)?32:224;
    CHECK_AUDIO(client->Start());
    GProUsb::PacketTimer timer;
    auto start=GProUsb::Clock::now();
    int sent=0,state=0;
    unsigned n=0,loud=0,edges=0;
    for(int i=0;i<600 && b.valid() && n<144000;i++) {
        if(b.requested()){ b.Push(source); ++sent; }
        timer.wait(start+std::chrono::milliseconds(10*(i+1)));
        UINT32 frames=0;
        CHECK_AUDIO(stream->GetNextPacketSize(&frames));
        while(frames && n<144000){
            BYTE* data=nullptr;DWORD flags=0;
            CHECK_AUDIO(stream->GetBuffer(&data,&frames,&flags,nullptr,nullptr));
            for(unsigned k=0;k<frames && n<144000;k++,n++){
                short v=0;
                if(!(flags&AUDCLNT_BUFFERFLAGS_SILENT))memcpy(&v,data+2*k,2);
                if(abs(v)>100){++loud;if(v>0 && state<0)++edges;state=v;}
            }
            CHECK_AUDIO(stream->ReleaseBuffer(frames));
            CHECK_AUDIO(stream->GetNextPacketSize(&frames));
        }
    }
    client->Stop();
    printf("sent=%d recorded=%u loud=%u rising=%u valid=%d\n",sent,n,loud,edges,int(b.valid()));
    if(!b.valid() || n!=144000 || loud<96000 || edges<2200 || edges>3300)return false;
    puts("PASS: captured synthetic 1 kHz PCM through Windows recording API");
    return true;
}
int testCapture() {
    WSADATA ws{};
    if(WSAStartup(MAKEWORD(2,2),&ws))return 1;
    try {
        std::atomic<bool> stop{false};
        GProUsb::Bridge b;
        b.open(GProUsb::clientPath(),stop);
        for(int i=0;i<100 && b.valid();++i)Sleep(100);
        if(!b.valid()||!b.enumerated())return 2;
        puts("PASS: USBip imported the full audio configuration over loopback");
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        if(!verify(b,false) && !verify(b,true))return 4;
        CoUninitialize();
    } catch(...) {printf("USB attach failed, error %lu\n",GetLastError());return 3;}
    WSACleanup();
    return 0;
}

int main(){
    int rc=testCapture();
    printf("USB microphone test: %s (code %d)\n",rc?"FAILED":"PASS",rc);
    if(!GetEnvironmentVariableW(L"GITHUB_ACTIONS",nullptr,0)){
        puts("Press Enter to exit.");
        getchar();
    }
    return rc;
}
