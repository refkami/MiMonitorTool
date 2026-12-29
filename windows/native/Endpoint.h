#pragma once
#include <setupapi.h>
#include <winioctl.h>
#include <ks.h>
#include <vector>
#include "Format.h"
#pragma comment(lib,"Setupapi.lib")

namespace NativeMic {
constexpr GUID capture={0x65e8773d,0x8f56,0x11d0,{0xa3,0xb9,0x00,0xa0,0xc9,0x22,0x31,0x96}};
constexpr wchar_t idle[]=L"已就绪 · 请在录音应用中选择 Redmi G Pro 27U Microphone";
constexpr wchar_t lost[]=L"原生麦克风不可用，请检查驱动或重新打开录音应用";
constexpr wchar_t active[]=L"正在向 Redmi G Pro 27U Microphone 传输声音";
struct Devices {
    HDEVINFO list=SetupDiGetClassDevsW(&capture,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
    ~Devices(){ if (list!=INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(list); }
};
class Endpoint {
    HANDLE handle=INVALID_HANDLE_VALUE;
    GProState session{};
    bool request(ULONG id,ULONG verb,void* value,DWORD size) {
        KSPROPERTY prop{};
        prop.Set=GProMicSet;
        prop.Id=id;
        prop.Flags=verb;
        DWORD done=0;
        return DeviceIoControl(handle,IOCTL_KS_PROPERTY,&prop,sizeof(prop),value,size,&done,nullptr)
            && (verb!=KSPROPERTY_TYPE_GET || done==size);
    }
public:
    Endpoint()=default;
    Endpoint(Endpoint const&)=delete;
    Endpoint& operator=(Endpoint const&)=delete;
    ~Endpoint() {
        if (handle!=INVALID_HANDLE_VALUE) {
            if (session.epoch) request(GProFlush,KSPROPERTY_TYPE_SET,&session,sizeof(session));
            CloseHandle(handle);
        }
    }
    bool open() {
        Devices devices;
        if (devices.list==INVALID_HANDLE_VALUE) throw lost;
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize=sizeof(iface);
        for (DWORD i=0;SetupDiEnumDeviceInterfaces(devices.list,nullptr,&capture,i,&iface);++i) {
            DWORD size=0;
            SetupDiGetDeviceInterfaceDetailW(devices.list,&iface,nullptr,0,&size,nullptr);
            if (size<sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || size>65536) continue;
            std::vector<BYTE> bytes(size);
            auto path=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(bytes.data());
            path->cbSize=sizeof(*path);
            SP_DEVINFO_DATA dev{};
            dev.cbSize=sizeof(dev);
            if (!SetupDiGetDeviceInterfaceDetailW(devices.list,&iface,path,size,nullptr,&dev)) continue;
            wchar_t hardware[512]{};
            if (!SetupDiGetDeviceRegistryPropertyW(devices.list,&dev,SPDRP_HARDWAREID,nullptr,
                reinterpret_cast<BYTE*>(hardware),sizeof(hardware)-sizeof(wchar_t),nullptr) ||
                _wcsicmp(hardware,L"ROOT\\GProMic")!=0) continue;
            handle=CreateFileW(path->DevicePath,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                               nullptr,OPEN_EXISTING,0,nullptr);
            if (handle==INVALID_HANDLE_VALUE) throw lost;
            return true;
        }
        return false;
    }
    bool demand() {
        GProState next{};
        if (!request(GProDemand,KSPROPERTY_TYPE_GET,&next,sizeof(next)) || next.abi!=GProAbi) throw lost;
        session=next;
        return session.epoch!=0;
    }
    void Push(MicWire::Frame const& frame) {
        GProPacket packet{};
        packet.state=session;
        std::memcpy(packet.pcm,frame.data(),sizeof(packet.pcm));
        bool ok=request(GProPcm,KSPROPERTY_TYPE_SET,&packet,sizeof(packet));
        SecureZeroMemory(&packet,sizeof(packet));
        if (!ok) {
            if (GetLastError()==ERROR_NOT_READY) throw idle;
            throw lost;
        }
    }
};
}
