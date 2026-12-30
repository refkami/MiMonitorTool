#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "BleClient.h"
#include "LanClient.h"
#include "LatestWrite.h"
#include "PresetEngine.h"
#include "TrayProtocol.h"
#include "UpdateCore.h"
#include "VolumeKeyPolicy.h"
#include "VolumeSyncQueue.h"

class AppState : public std::enable_shared_from_this<AppState>
{
public:
    using Dispatch = std::function<void(std::function<void()>)>;
    explicit AppState(Dispatch dispatch);
    ~AppState();

    AppState(AppState const&) = delete;
    AppState& operator=(AppState const&) = delete;

    TrayProtocol::Snapshot Snapshot() const;
    std::string const& ActivePresetId() const { return m_presets.ActivePresetId(); }
    std::string const& PresetsJson() const;
    std::string LastScanResultsJson() const { return m_scanResultsJson; }
    std::vector<GPro::PresetGroup> const& Presets() const { return m_presets.Presets(); }

    void AddChangeHandler(std::function<void()> handler);
    std::function<void()> OnPresetsChanged;
    std::function<void()> OnHudRequested;
    std::function<void()> OnBluetoothDeadlineChanged;

    bool Online() const { return m_online; }
    bool AdbMissing() const { return m_adbMissing; }
    bool Configured() const { return m_configured; }
    bool Bluetooth() const { return m_bluetooth; }
    bool Lan() const { return m_lan; }
    bool IsCompanion() const { return m_lan || m_bluetooth; }
    bool CanCaptureVolumeKeys() const { return m_online && m_lastKnownVolume >= 0; }
    std::wstring CurrentSourceName() const { return GPro::SourceNameW(m_monitor.source); }

    void Refresh(bool fromTimer = false);
    void RefreshFull();
    void DeviceChanged();
    void ReloadSettings();
    void StopBluetooth();
    void TickBluetooth();
    Ble::Client::Clock::time_point BluetoothDeadline() const;
    void CancelDrags();

    // Windows HDR/SDR polling (called on timer & WM_DISPLAYCHANGE)
    void PollWindowsHdr();

    // Volume key takeover
    void HandleVolumeKey(VolumeKeyAction action);
    void ResetVolumeAcceleration() { m_volumeAccelerator.Reset(); }

    // Core & Extended Hardware Controls
    void SwitchSource(int sourceId);
    void BeginVolumeDrag();
    void SetVolume(int target);
    void BeginBacklightDrag();
    void SetBacklight(int target);
    void ToggleMute();
    void SetParam(std::string const& key, int value);
    void SetColorGains(int r, int g, int b);
    void SetScreenLight(int mode, int brightness, int colorTemp, int colorValue);
    void SetBackLight(int mode, int color);
    void SendRemoteKey(std::string const& keycode);
    void ResetPictureMode();

    // Preset Group Switching & Management
    void ApplyPresetById(std::string const& id, bool showHud = true);
    void CyclePreset();
    void RestoreBaseline();
    void CaptureNewPreset(std::string const& name);
    void UpdatePresetSlot(std::string const& id);
    void ReplacePresetsFromJson(std::string const& jsonText);

    // LAN Scan, Companion Discovery & One-Click Companion APK Install
    void StartLanScan();
    void StartLanDiscovery();
    void InstallCompanionApp(std::wstring const& adbAddress);

    void InstallUpdate();
    void CheckForUpdates(bool manual);
    void IgnoreAvailableUpdate();

private:
    void Post(std::function<void()> callback);
    void Notify();
    void PersistPresets();
    void ShowActionHud(std::wstring const& title, std::wstring const& subtitle);
    void ShowVolumeHud();

    void PollOnce(GPro::MonitorState polled, bool needDeploy, bool full, uint64_t volumeRevision, uint64_t paramRevision, uint64_t connection);
    void HoldParam(std::string const& key, std::chrono::milliseconds duration = std::chrono::milliseconds(2500));
    bool IsParamHeld(std::string const& key, std::chrono::steady_clock::time_point now) const;
    void RestoreHeldParams(GPro::MonitorState const& previous, std::chrono::steady_clock::time_point now);
    void StartLan();
    void StopLan();
    void StartBluetooth();
    void BluetoothStatus(Ble::Status status);
    void RefreshBluetooth(bool full = false, Ble::Error retainedError = {}, Ble::Command command = {});
    void SendBluetooth(Ble::Command command, int value, Ble::Client::Completion completion);
    void SendBluetoothRaw(Ble::Command command, std::string line, Ble::Client::Completion completion);
    void ApplyBluetoothState(Ble::Response const& response);
    void RecordBluetoothAudio(std::optional<Ble::Response> const& response);
    void ReconcileBluetoothAudio();
    void FlushBluetoothVolume();
    void CancelBluetoothVolume();
    void ApplyVolume(int target, std::chrono::milliseconds debounce = {});
    void EnqueueVolume(int target, std::chrono::milliseconds debounce);
    void ApplyPresetPayload(std::map<std::string, int> const& payload, std::string const& presetName, bool isHdr, bool showHud);
    bool UpdateResolvedModel();

    Dispatch m_dispatch;
    std::vector<std::function<void()>> m_handlers;

    GPro::MonitorState m_monitor{};
    GPro::PresetStore m_presets;
    mutable std::string m_cachedPresetsJson;
    std::string m_scanResultsJson{ "[]" };

    bool m_online{ false };
    bool m_adbMissing{ false };
    bool m_configured{ false };
    bool m_scanningLan{ false };
    bool m_installingCompanion{ false };
    std::wstring m_installStatus;
    int m_lastKnownVolume{ -1 };
    int m_lastKnownBacklight{ -1 };
    bool m_draggingVolume{ false };
    bool m_draggingBacklight{ false };
    bool m_jarReady{ false };
    int m_restoreVolume{ 1 };
    uint64_t m_volumeRevision{ 0 };
    uint64_t m_paramWriteRevision{ 0 };
    uint64_t m_sourceRevision{}, m_companionSession{};
    bool m_fullRefreshPending{};
    LatestWrite m_backlightWrites;
    void WriteBacklight(LatestWrite::Job job);
    std::map<std::string, std::chrono::steady_clock::time_point> m_paramHoldUntil;

    std::wstring m_hudTitle;
    std::wstring m_hudSubtitle;
    std::wstring m_monitorName{ L"小米显示器" };
    std::wstring m_detectedModelDetail{ L"自动识别中..." };
    GPro::MonitorModel m_detectedModel{ GPro::MonitorModel::Auto };
    GPro::MonitorModel m_effectiveModel{ GPro::MonitorModel::Auto };
    GPro::MonitorCapabilities m_capabilities{};
    std::string m_androidModelId;
    std::string m_androidProductModel;
    std::string m_androidDeviceCode;
    std::string m_androidMarketName;
    std::string m_edidProductCode;
    std::string m_edidFriendlyName;
    int m_displayWidth{ 0 };
    int m_displayHeight{ 0 };
    int m_displayRefreshHz{ 0 };
    bool m_hudIsVolume{ true };

    std::optional<bool> m_lastWindowsHdr;
    std::chrono::steady_clock::time_point m_hdrAutoFollowSuppressUntil{};

    VolumeStepAccelerator m_volumeAccelerator;
    std::unique_ptr<VolumeSyncQueue> m_volumeQueue;
    std::chrono::steady_clock::time_point m_volumeHoldUntil{};
    std::chrono::steady_clock::time_point m_backlightHoldUntil{};

    std::atomic<bool> m_polling{ false };
    std::atomic<uint64_t> m_connection{ 0 };
    std::atomic<uint64_t> m_presetApplyGeneration{ 0 };
    bool m_bluetooth{ false };
    bool m_lan{ false };
    Ble::Status m_bleStatus{};
    Ble::Error m_bleError{};
    Ble::Command m_bleCommand{};
    std::shared_ptr<Ble::Client> m_ble;
    std::shared_ptr<Lan::Client> m_lanClient;
    std::optional<int> m_confirmedBleVolume, m_pendingBleVolume;
    bool m_confirmedBleMuted{}, m_bleVolumeInFlight{}, m_bleStateInFlight{}, m_bleBacklightInFlight{};
    unsigned m_bleMutePending{};
    uint64_t m_bleAudioRevision{}, m_bleBacklightRevision{};
    Ble::Client::Clock::time_point m_bleVolumeDue = Ble::Client::Clock::time_point::max();

    GProUpdate::ReleaseInfo m_preview;
    bool m_updateCheckInFlight{ false };
    GProUpdate::Status m_updateStatus{ GProUpdate::Status::Idle };
    bool m_updateBannerVisible{ false };
    std::string m_currentVersion{ GPRO_APP_VERSION };
    std::string m_latestVersion;
    std::wstring m_updateUrl;
    std::wstring m_updateMessage;
};
