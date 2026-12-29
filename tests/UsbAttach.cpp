#define NOMINMAX
#define GPRO_USB_TEST
#include "../windows/usbmic/Bridge.h"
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
    } catch(...) {printf("USB attach failed, error %lu\n",GetLastError());return 3;}
    WSACleanup();
}
