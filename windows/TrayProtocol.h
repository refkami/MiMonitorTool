#pragma once

#include <windows.h>

#include "BleProtocolCore.h"
#include "MonitorTypes.h"

// IPC protocol between lightweight Win32 TrayHost process and disposable WinUI 3 UI process.
namespace TrayProtocol
{
    constexpr UINT Ready        = WM_APP + 110;
    constexpr UINT Retire       = WM_APP + 111;
    constexpr UINT Present      = WM_APP + 112;
    constexpr UINT StateChanged = WM_APP + 113;

    // COPYDATA payload identifiers (Tray -> UI and UI -> Tray)
    constexpr ULONG_PTR SnapshotId         = 1;
    constexpr ULONG_PTR PresetsJsonId      = 2;
    constexpr ULONG_PTR SetParamPayloadId  = 3;
    constexpr ULONG_PTR ApplyPresetId      = 4;
    constexpr ULONG_PTR SavePresetsJsonId  = 5;
    constexpr ULONG_PTR CapturePresetId    = 6;
    constexpr ULONG_PTR UpdatePresetSlotId = 7;
    constexpr ULONG_PTR SetColorGainsId    = 8;
    constexpr ULONG_PTR SetScreenLightId   = 9;
    constexpr ULONG_PTR SendKeyId          = 10;
    constexpr ULONG_PTR ScanResultsJsonId  = 11;
    constexpr ULONG_PTR InstallCompanionId = 12;
    constexpr ULONG_PTR SetBackLightId     = 13;

    enum class View { TogglePanel, Panel, Settings, SettingsPresets, Remote, Hud, PreviewHud };

    enum class Command : UINT
    {
        Refresh = WM_APP + 120,
        RefreshFull,
        SwitchSource,
        BeginVolumeDrag,
        SetVolume,
        BeginBacklightDrag,
        SetBacklight,
        ToggleMute,
        ResetPictureMode,
        DeviceChanged,
        SetCapture,
        StartLanScan,
        StartLanDiscovery,
        CyclePreset,
        RestoreBaseline,
        ReloadSettings,
        CheckForUpdates,
        IgnoreUpdate,
        InstallUpdate,
        Exit
    };

    struct SetParamPayload
    {
        char key[64]{};
        int value{ 0 };
    };

    struct ColorGainsPayload
    {
        int r{ 1024 };
        int g{ 1024 };
        int b{ 1024 };
    };

    struct ScreenLightPayload
    {
        int mode{ 4 };
        int brightness{ 9 };
        int colorTemp{ 1 };
        int colorValue{ 0 };
    };

    struct BackLightPayload
    {
        int mode{ 0 };
        int color{ 0 };
    };

    struct Snapshot
    {
        GPro::MonitorState monitor{};
        bool online{};
        bool adbMissing{};
        bool configured{};
        bool bluetooth{};
        bool lan{};
        bool scanningLan{};
        bool installingCompanion{};
        Ble::Status bleStatus{};
        Ble::Error bleError{};
        Ble::Command bleCommand{};
        char activePresetId[64]{};
        wchar_t hudTitle[96]{};
        wchar_t hudSubtitle[128]{};
        wchar_t installStatus[128]{};
        wchar_t monitorName[64]{};
        wchar_t detectedModelDetail[128]{};
        GPro::MonitorModel effectiveModel{ GPro::MonitorModel::Auto };
        GPro::MonitorModel detectedModel{ GPro::MonitorModel::Auto };
        bool hasUsbC{ true };
        bool hasEarc{ true };
        bool hasGameTimer{ true };
        bool hasStopwatch{ true };
        bool fpsBinaryOnly{ false };
        bool hasBackRgbLight{ false };
        bool hasDynamicDefinition{ true };
        bool hasBlackStretch{ true };
        int displayWidth{ 0 };
        int displayHeight{ 0 };
        int displayRefreshHz{ 0 };
        bool hudIsVolume{ true };

        // App update check state (stable releases only)
        int updateStatus{ 0 }; // GProUpdate::Status
        bool updateBannerVisible{ false };
        wchar_t currentVersion[32]{};
        wchar_t latestVersion[32]{};
        wchar_t updateUrl[256]{};
        wchar_t updateMessage[128]{};
    };
}
