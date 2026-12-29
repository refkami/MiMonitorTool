#define NOMINMAX
#define GPRO_USB_TEST
#include "../windows/usbmic/Bridge.h"
#include <mmsystem.h>
#include <cstdlib>
#pragma comment(lib,"winmm.lib")
static bool verify(GProUsb::Bridge& b) {
    WAVEFORMATEX fmt{WAVE_FORMAT_PCM,1,48000,96000,2,16,0};
    HWAVEIN in=nullptr;
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!event)return false;
    for(UINT i=0;i<waveInGetNumDevs();++i){
        WAVEINCAPSW c{};
        if(!waveInGetDevCapsW(i,&c,sizeof(c)) && wcsstr(c.szPname,L"Redmi G Pro 27U")){
            auto e=waveInOpen(&in,i,&fmt,reinterpret_cast<DWORD_PTR>(event),0,CALLBACK_EVENT);
            printf("Selected GPro USB capture, waveInOpen=%u\n",e);
            break;
        }
    }
    if(!in) {CloseHandle(event);return false;}
    std::array<unsigned char,960> source{};
    for (size_t i=0;i<480;++i)
        source[2*i+1]=(i%48<24)?32:224;
    std::array<short,48000*3> samples{};
    WAVEHDR header{};
    header.lpData=reinterpret_cast<char*>(samples.data());
    header.dwBufferLength=sizeof(samples);
    bool ok=!waveInPrepareHeader(in,&header,sizeof(header)) &&
        !waveInAddBuffer(in,&header,sizeof(header)) && !waveInStart(in);
    auto start=GProUsb::Clock::now();
    int sent=0;
    if(ok)for(int i=0;i<600 && b.valid();i++) {
        if(b.requested()){ b.Push(source); ++sent; }
        std::this_thread::sleep_until(start+std::chrono::milliseconds(10*(i+1)));
        if(WaitForSingleObject(event,0)==WAIT_OBJECT_0 && (header.dwFlags&WHDR_DONE))break;
    }
    waveInReset(in);
    waveInUnprepareHeader(in,&header,sizeof(header));
    waveInClose(in);
    CloseHandle(event);
    unsigned n=header.dwBytesRecorded/2, loud=0,edges=0;
    int state=0;
    for(unsigned i=0;i<n;i++){
        int v=samples[i];
        if(abs(v)>100){
            ++loud;
            if(v>0 && state<0)++edges;
            state=v;
        }
    }
    printf("sent=%d recorded=%u loud=%u rising=%u valid=%d\n",sent,n,loud,edges,int(b.valid()));
    if(!ok || !b.valid() || n!=samples.size() || loud<96000 || edges<2200 || edges>3300)return false;
    puts("PASS: captured synthetic 1 kHz PCM through Windows recording API");
    return true;
}
int main() {
    WSADATA ws{};
    if(WSAStartup(MAKEWORD(2,2),&ws))return 1;
    try {
        std::atomic<bool> stop{false};
        GProUsb::Bridge b;
        b.open(GProUsb::clientPath(),stop);
        for(int i=0;i<100 && b.valid();++i)Sleep(100);
        if (b.valid()) {
            system("powershell -NoProfile -Command \"Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -match 'VID_1209' -or $_.Class -eq 'AudioEndpoint' } | Format-Table -AutoSize Status,Class,FriendlyName,InstanceId\"");
        }
        if(!b.valid()||!b.enumerated())return 2;
        puts("PASS: USBip imported the full audio configuration over loopback");
        if(!verify(b))return 4;
    } catch(...) {printf("USB attach failed, error %lu\n",GetLastError());return 3;}
    WSACleanup();
}
