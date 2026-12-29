// Run only by the machine-wide installer from protected Program Files.
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <setupapi.h>
#include <newdev.h>
#include <string>
#pragma comment(lib,"setupapi.lib")
#pragma comment(lib,"newdev.lib")

namespace {
constexpr GUID media={0x4d36e96c,0xe325,0x11ce,{0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
constexpr wchar_t hardware[]=L"ROOT\\GProMic\0";
struct List {
    HDEVINFO set=SetupDiGetClassDevsW(&media,L"ROOT",nullptr,0);
    ~List(){ if(set!=INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set); }
};
bool matches(HDEVINFO list,SP_DEVINFO_DATA& device) {
    wchar_t ids[512]{};
    DWORD type=0;
    return SetupDiGetDeviceRegistryPropertyW(list,&device,SPDRP_HARDWAREID,&type,
        reinterpret_cast<BYTE*>(ids),sizeof(ids)-sizeof(wchar_t),nullptr)
        && type==REG_MULTI_SZ && !_wcsicmp(ids,hardware);
}
int failure() { DWORD e=GetLastError(); return e ? static_cast<int>(e) : ERROR_GEN_FAILURE; }
}

int wmain(int argc,wchar_t** argv) {
    if (argc!=2) return ERROR_INVALID_PARAMETER;
    bool remove=!wcscmp(argv[1],L"remove");
    if (!remove && wcscmp(argv[1],L"install")) return ERROR_INVALID_PARAMETER;
    wchar_t self[MAX_PATH]{};
    auto n=GetModuleFileNameW(nullptr,self,MAX_PATH);
    if (!n || n>=MAX_PATH) return ERROR_BAD_PATHNAME;
    std::wstring path(self);
    path.resize(path.find_last_of(L'\\')+1);
    path+=L"GProMic.inf";
    if (GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES) return ERROR_FILE_NOT_FOUND;
    List devices;
    if (devices.set==INVALID_HANDLE_VALUE) return failure();
    SP_DEVINFO_DATA dev{};
    dev.cbSize=sizeof(dev);
    bool present=false;
    for (DWORD i=0;SetupDiEnumDeviceInfo(devices.set,i,&dev);++i) {
        if (matches(devices.set,dev)) { present=true; break; }
    }
    if (!present && GetLastError()!=ERROR_NO_MORE_ITEMS) return failure();
    BOOL reboot=FALSE;
    if (remove) {
        if (present && !DiUninstallDevice(nullptr,devices.set,&dev,0,&reboot)) return failure();
        BOOL pending=FALSE;
        if (!DiUninstallDriverW(nullptr,path.c_str(),0,&pending) && GetLastError()!=ERROR_NOT_FOUND)
            return failure();
        return pending || reboot ? ERROR_SUCCESS_REBOOT_REQUIRED : 0;
    }
    if (!present) {
        if (!SetupDiCreateDeviceInfoW(devices.set,L"MEDIA",&media,L"Redmi G Pro 27U Microphone",
                                      nullptr,DICD_GENERATE_ID,&dev) ||
            !SetupDiSetDeviceRegistryPropertyW(devices.set,&dev,SPDRP_HARDWAREID,
                                               reinterpret_cast<const BYTE*>(hardware),sizeof(hardware)) ||
            !SetupDiCallClassInstaller(DIF_REGISTERDEVICE,devices.set,&dev)) return failure();
    }
    if (!UpdateDriverForPlugAndPlayDevicesW(nullptr,hardware,path.c_str(),INSTALLFLAG_NONINTERACTIVE,&reboot)) {
        int error=failure();
        if (!present) DiUninstallDevice(nullptr,devices.set,&dev,0,nullptr);
        return error;
    }
    return reboot ? ERROR_SUCCESS_REBOOT_REQUIRED : 0;
}
