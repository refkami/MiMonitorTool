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
        for(int i=0;i<160 && b.valid();++i)Sleep(100);
        if(!b.valid()||!b.enumerated())return 2;
        puts("PASS: USBip imported the full audio configuration over loopback");
    } catch(...) {printf("USB attach failed, error %lu\n",GetLastError());return 3;}
    WSACleanup();
}
