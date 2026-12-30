#include "pch.h"

#include "AppState.h"
#include "Adb.h"
#include "Config.h"
#include "Device.h"
#include "HdrMonitor.h"
#include "Log.h"
#include "NetworkScan.h"
#include "UpdateChecker.h"
#include "Util.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace
{
    constexpr auto kVolumeHoldAfterRelease = std::chrono::milliseconds(1500);
    constexpr auto kVolumeHoldAfterApply   = std::chrono::milliseconds(1200);
    constexpr auto kBacklightHoldAfterSet  = std::chrono::milliseconds(1500);

    std::string EscapeSimpleJson(std::string const& s)
    {
        std::string out;
        for (char c : s)
        {
            if (c == '"' || c == '\\') out.push_back('\\');
            out.push_back(c);
        }
        return out;
    }
}

AppState::AppState(Dispatch dispatch) : m_dispatch(std::move(dispatch))
{
    auto path = Config::PresetsFilePathUtf8();
    if (!m_presets.LoadFromFile(path))
    {
        m_presets.LoadDefaults();
        m_presets.SaveToFile(path);
    }
}

AppState::~AppState() = default;

TrayProtocol::Snapshot AppState::Snapshot() const
{
    TrayProtocol::Snapshot snap{};
    snap.monitor = m_monitor;
    snap.online = m_online;
    snap.adbMissing = m_adbMissing;
    snap.configured = m_configured;
    snap.bluetooth = m_bluetooth;
    snap.lan = m_lan;
    snap.scanningLan = m_scanningLan;
    snap.installingCompanion = m_installingCompanion;
    snap.bleStatus = m_bleStatus;
    snap.bleError = m_bleError;
    snap.bleCommand = m_bleCommand;
    strncpy_s(snap.activePresetId, m_presets.ActivePresetId().c_str(), _TRUNCATE);
    wcsncpy_s(snap.hudTitle, m_hudTitle.c_str(), _TRUNCATE);
    wcsncpy_s(snap.hudSubtitle, m_hudSubtitle.c_str(), _TRUNCATE);
    wcsncpy_s(snap.installStatus, m_installStatus.c_str(), _TRUNCATE);
    wcsncpy_s(snap.monitorName, m_monitorName.c_str(), _TRUNCATE);
    wcsncpy_s(snap.detectedModelDetail, m_detectedModelDetail.c_str(), _TRUNCATE);
    snap.effectiveModel = m_effectiveModel;
    snap.detectedModel = m_detectedModel;
    snap.hasUsbC = m_capabilities.hasUsbC;
    snap.hasEarc = m_capabilities.hasEarc;
    snap.hasGameTimer = m_capabilities.hasGameTimer;
    snap.hasStopwatch = m_capabilities.hasStopwatch;
    snap.fpsBinaryOnly = m_capabilities.fpsBinaryOnly;
    snap.hasBackRgbLight = m_capabilities.hasBackRgbLight;
    snap.hasDynamicDefinition = m_capabilities.hasDynamicDefinition;
    snap.hasBlackStretch = m_capabilities.hasBlackStretch;
    snap.displayWidth = m_displayWidth;
    snap.displayHeight = m_displayHeight;
    snap.displayRefreshHz = m_displayRefreshHz;
    snap.hudIsVolume = m_hudIsVolume;

    snap.updateStatus = static_cast<int>(m_updateStatus);
    snap.updateBannerVisible = m_updateBannerVisible;
    wcsncpy_s(snap.currentVersion, Config::Utf8ToWide(m_currentVersion).c_str(), _TRUNCATE);
    wcsncpy_s(snap.latestVersion, Config::Utf8ToWide(m_latestVersion).c_str(), _TRUNCATE);
    wcsncpy_s(snap.updateUrl, m_updateUrl.c_str(), _TRUNCATE);
    wcsncpy_s(snap.updateMessage, m_updateMessage.c_str(), _TRUNCATE);
    return snap;
}

std::string const& AppState::PresetsJson() const
{
    if (m_cachedPresetsJson.empty()) m_cachedPresetsJson = m_presets.SaveToJson();
    return m_cachedPresetsJson;
}

void AppState::PersistPresets()
{
    m_cachedPresetsJson.clear();
    m_presets.SaveToFile(Config::PresetsFilePathUtf8());
    if (OnPresetsChanged) OnPresetsChanged();
    Notify();
}

void AppState::AddChangeHandler(std::function<void()> handler)
{
    if (handler) m_handlers.push_back(std::move(handler));
}

void AppState::Post(std::function<void()> callback)
{
    m_dispatch(std::move(callback));
}

void AppState::Notify()
{
    for (auto const& handler : m_handlers) handler();
}

void AppState::ShowActionHud(std::wstring const& title, std::wstring const& subtitle)
{
    m_hudIsVolume = false;
    m_hudTitle = title;
    m_hudSubtitle = subtitle;
    Notify();
    if (OnHudRequested) OnHudRequested();
}

void AppState::ShowVolumeHud()
{
    m_hudIsVolume = true;
    m_hudTitle = m_monitorName + L" · 显示器音量";
    m_hudSubtitle.clear();
    Notify();
    if (OnHudRequested) OnHudRequested();
}

void AppState::CancelDrags()
{
    if (m_draggingVolume) m_volumeHoldUntil = {};
    if (m_draggingBacklight) m_backlightHoldUntil = {};
    m_draggingVolume = m_draggingBacklight = false;
}

bool AppState::UpdateResolvedModel()
{
    auto detected = GPro::DetectMonitorModel(
        m_androidModelId,
        m_androidProductModel,
        m_androidDeviceCode,
        m_androidMarketName,
        m_edidProductCode,
        m_edidFriendlyName);
    auto overrideModel = GPro::ParseMonitorModel(Config::MonitorModelOverride());
    auto effective = (overrideModel != GPro::MonitorModel::Auto) ? overrideModel : detected;
    auto caps = GPro::CapabilitiesFor(effective);

    std::wstring displayName = L"小米显示器";
    if (overrideModel != GPro::MonitorModel::Auto)
    {
        displayName = GPro::MonitorModelDisplayNameW(overrideModel);
    }
    else if (detected != GPro::MonitorModel::Auto)
    {
        displayName = GPro::MonitorModelDisplayNameW(detected);
    }
    else if (!m_edidFriendlyName.empty())
    {
        displayName = Config::Utf8ToWide(m_edidFriendlyName);
    }
    else if (!m_edidProductCode.empty())
    {
        displayName = Config::Utf8ToWide(m_edidProductCode);
    }

    std::wstring detail;
    if (detected != GPro::MonitorModel::Auto)
        detail = GPro::MonitorModelDisplayNameW(detected);
    else
        detail = L"未识别到已知机型（默认全功能）";

    std::wstring tags;
    if (!m_edidProductCode.empty())
        tags += L"EDID: " + Config::Utf8ToWide(m_edidProductCode);
    if (!m_androidProductModel.empty())
    {
        if (!tags.empty()) tags += L" · ";
        tags += L"设备: " + Config::Utf8ToWide(m_androidProductModel);
    }
    if (!tags.empty()) detail += L"（" + tags + L"）";

    bool changed = (m_detectedModel != detected) ||
                   (m_effectiveModel != effective) ||
                   (m_capabilities.hasUsbC != caps.hasUsbC) ||
                   (m_capabilities.hasEarc != caps.hasEarc) ||
                   (m_monitorName != displayName) ||
                   (m_detectedModelDetail != detail);
    m_detectedModel = detected;
    m_effectiveModel = effective;
    m_capabilities = caps;
    m_monitorName = std::move(displayName);
    m_detectedModelDetail = std::move(detail);
    return changed;
}

void AppState::ReloadSettings()
{
    UpdateResolvedModel();
    PollWindowsHdr();
    Notify();
}

void AppState::PollWindowsHdr()
{
    auto displays = HdrMonitor::EnumerateDisplays();
    auto target = HdrMonitor::ResolveTargetDisplay(displays, Config::HdrTargetDisplayId());

    m_edidProductCode = target ? Config::WideToUtf8(target->productCode) : std::string{};
    m_edidFriendlyName = target ? Config::WideToUtf8(target->friendlyName) : std::string{};
    int newW = target ? target->width : 0;
    int newH = target ? target->height : 0;
    int newHz = target ? target->refreshHz : 0;
    bool modeChanged = (m_displayWidth != newW) || (m_displayHeight != newH) || (m_displayRefreshHz != newHz);
    m_displayWidth = newW;
    m_displayHeight = newH;
    m_displayRefreshHz = newHz;
    bool modelChanged = UpdateResolvedModel() || modeChanged;

    auto hdr = target ? HdrMonitor::QueryWindowsHdrEnabled(target->deviceName) : std::nullopt;
    if (!target || !hdr)
    {
        // Monitor turned off or disconnected: reset baseline so power-on is not treated as an HDR toggle
        m_lastWindowsHdr.reset();
        if (modelChanged) Notify();
        return;
    }

    bool prevKnown = m_lastWindowsHdr.has_value();
    bool changed = prevKnown && (*m_lastWindowsHdr != *hdr);
    m_lastWindowsHdr = *hdr;
    bool stateChanged = modelChanged || (m_monitor.windowsHdr != *hdr);
    m_monitor.windowsHdr = *hdr;

    auto now = std::chrono::steady_clock::now();
    if (changed && m_online && !m_monitor.screenOff && now >= m_hdrAutoFollowSuppressUntil)
    {
        m_hdrAutoFollowSuppressUntil = now + std::chrono::seconds(3);
        Log::Line(std::wstring(L"Windows HDR state changed -> ") + (*hdr ? L"HDR" : L"SDR"));
        if (Config::HdrAutoFollowPreset() && !m_presets.ActivePresetId().empty())
        {
            // Only apply the SDR/HDR picture slot; never re-apply EDID (320Hz/FreeSync), source, or systemHdr!
            if (auto const* preset = m_presets.FindById(m_presets.ActivePresetId()))
            {
                auto picPayload = GPro::ComposePictureSlotPayload(*preset, *hdr);
                if (!picPayload.empty())
                    ApplyPresetPayload(picPayload, preset->name, *hdr, true);
            }
        }
    }
    if (stateChanged) Notify();
}

void AppState::HoldParam(std::string const& key, std::chrono::milliseconds duration)
{
    ++m_paramWriteRevision;
    if (key=="source") ++m_sourceRevision;
    m_paramHoldUntil[key] = std::chrono::steady_clock::now() + duration;
}

bool AppState::IsParamHeld(std::string const& key, std::chrono::steady_clock::time_point now) const
{
    auto it = m_paramHoldUntil.find(key);
    return it != m_paramHoldUntil.end() && now < it->second;
}

void AppState::RestoreHeldParams(GPro::MonitorState const& prev, std::chrono::steady_clock::time_point now)
{
    if (IsParamHeld("source", now))             m_monitor.source = prev.source;
    if (IsParamHeld("picture_mode", now))       m_monitor.pictureMode = prev.pictureMode;
    if (IsParamHeld("local_dimming", now))      m_monitor.localDimming = prev.localDimming;
    if (IsParamHeld("light_sensor", now))       m_monitor.lightSensor = prev.lightSensor;
    if (IsParamHeld("black_level", now))        m_monitor.blackLevel = prev.blackLevel;
    if (IsParamHeld("contrast", now))           m_monitor.contrast = prev.contrast;
    if (IsParamHeld("saturation", now))         m_monitor.saturation = prev.saturation;
    if (IsParamHeld("hue", now))                m_monitor.hue = prev.hue;
    if (IsParamHeld("sharpness", now))          m_monitor.sharpness = prev.sharpness;
    if (IsParamHeld("color_temp", now))         m_monitor.colorTemp = prev.colorTemp;
    if (IsParamHeld("color_gains", now))
    {
        m_monitor.redGain = prev.redGain;
        m_monitor.greenGain = prev.greenGain;
        m_monitor.blueGain = prev.blueGain;
    }
    if (IsParamHeld("hdr_tone_mapping", now))   m_monitor.hdrToneMapping = prev.hdrToneMapping;
    if (IsParamHeld("dynamic_definition", now)) m_monitor.dynamicDefinition = prev.dynamicDefinition;
    if (IsParamHeld("black_stretch", now))      m_monitor.blackStretch = prev.blackStretch;
    if (IsParamHeld("memc", now))               m_monitor.memc = prev.memc;
    if (IsParamHeld("response_time", now))      m_monitor.responseTime = prev.responseTime;
    if (IsParamHeld("gamut", now))              m_monitor.gamut = prev.gamut;
    if (IsParamHeld("freesync", now))           m_monitor.freesync = prev.freesync;
    if (IsParamHeld("mode_320", now))           m_monitor.mode320 = prev.mode320;
    if (IsParamHeld("crosshair", now))          m_monitor.crosshair = prev.crosshair;
    if (IsParamHeld("dynamic_crosshair", now))  m_monitor.dynamicCrosshair = prev.dynamicCrosshair;
    if (IsParamHeld("sniper_scope", now))       m_monitor.sniperScope = prev.sniperScope;
    if (IsParamHeld("sniper_night", now))       m_monitor.sniperNight = prev.sniperNight;
    if (IsParamHeld("fps_counter", now))        m_monitor.fpsCounter = prev.fpsCounter;
    if (IsParamHeld("fps_counter_legacy", now)) m_monitor.fpsCounterLegacy = prev.fpsCounterLegacy;
    if (IsParamHeld("stopwatch", now))          m_monitor.stopwatch = prev.stopwatch;
    if (IsParamHeld("game_timer", now))         m_monitor.gameTimer = prev.gameTimer;
    if (IsParamHeld("screen_light", now))
    {
        m_monitor.lightMode = prev.lightMode;
        m_monitor.lightBrightness = prev.lightBrightness;
        m_monitor.lightTemp = prev.lightTemp;
        m_monitor.lightColor = prev.lightColor;
    }
    if (IsParamHeld("back_light", now))
    {
        m_monitor.backLightMode = prev.backLightMode;
        m_monitor.backLightColor = prev.backLightColor;
    }
    if (IsParamHeld("sound_output", now))       m_monitor.soundOutput = prev.soundOutput;
}

void AppState::Refresh(bool fromTimer)
{
    // The tray has a dedicated 3 s HDR timer. Manual refresh still queries immediately.
    if (!fromTimer) PollWindowsHdr();
    if (IsCompanion())
    {
        if (!fromTimer)
        {
            if (m_online) RefreshBluetooth(false);
            else if (m_lan) StartLan();
            else StartBluetooth();
        }
        return;
    }
    if (fromTimer && (m_draggingVolume || (m_volumeQueue && m_volumeQueue->Busy()))) return;
    if (m_polling.exchange(true)) return;
    bool needDeploy = !m_jarReady;
    auto volumeRevision = m_volumeRevision;
    auto paramRevision = m_paramWriteRevision;
    auto connection = m_connection.load();
    auto snapshot = m_monitor;
    auto self = shared_from_this();
    try
    {
        std::thread([self, snapshot, needDeploy, volumeRevision, paramRevision, connection] {
            self->PollOnce(snapshot, needDeploy, false, volumeRevision, paramRevision, connection);
        }).detach();
    }
    catch (...) { m_polling = false; }
}

void AppState::RefreshFull()
{
    PollWindowsHdr();
    if (IsCompanion())
    {
        if (m_online) RefreshBluetooth(true);
        return;
    }
    if (m_polling.exchange(true)) return;
    bool needDeploy = !m_jarReady;
    auto volumeRevision = m_volumeRevision;
    auto paramRevision = m_paramWriteRevision;
    auto connection = m_connection.load();
    auto snapshot = m_monitor;
    auto self = shared_from_this();
    try
    {
        std::thread([self, snapshot, needDeploy, volumeRevision, paramRevision, connection] {
            self->PollOnce(snapshot, needDeploy, true, volumeRevision, paramRevision, connection);
        }).detach();
    }
    catch (...) { m_polling = false; }
}

void AppState::PollOnce(GPro::MonitorState polled, bool needDeploy, bool full, uint64_t volumeRevision, uint64_t paramRevision, uint64_t connection)
{
    std::optional<std::wstring> address;
    bool adbFound = false;
    bool online = false;
    bool deployedOk = false;

    try
    {
        address = Config::DeviceAddress();
        adbFound = Adb::Binary().has_value();
        if (connection == m_connection && address && adbFound)
        {
            online = Adb::Connect();
            if (online && connection == m_connection)
            {
                if (needDeploy)
                {
                    deployedOk = Mtk::DeployAllJars();
                    if (!deployedOk) Log::Line(L"ADB: DeployAllJars failed, will retry");
                }
                if (full || needDeploy)
                {
                    Device::QueryFullStateAdb(polled);
                }
                else
                {
                    Device::QueryQuickStateAdb(polled);
                }
            }
        }
    }
    catch (...) {}

    auto self = shared_from_this();
    Post([self, address, adbFound, online, deployedOk, polled, needDeploy, volumeRevision, paramRevision, connection] {
        if (connection != self->m_connection || Config::DeviceAddress() != address)
        {
            self->m_polling = false;
            if (!self->IsCompanion()) self->Refresh();
            return;
        }
        auto now = std::chrono::steady_clock::now();
        self->m_configured = address.has_value();
        self->m_adbMissing = !adbFound;
        self->m_online = online;
        if (!online)
        {
            self->m_volumeAccelerator.Reset();
            if (self->m_volumeQueue) self->m_volumeQueue->Cancel();
        }
        else if (paramRevision == self->m_paramWriteRevision)
        {
            bool preserveBacklight = now < self->m_backlightHoldUntil || self->m_draggingBacklight || self->m_backlightWrites.Busy();
            bool preserveVolume = (volumeRevision != self->m_volumeRevision) || self->m_draggingVolume ||
                                  (self->m_volumeQueue && self->m_volumeQueue->Busy()) || now < self->m_volumeHoldUntil;
            GPro::MonitorState prev = self->m_monitor;

            self->m_monitor = polled;
            self->m_monitor.windowsHdr = prev.windowsHdr;
            self->RestoreHeldParams(prev, now);
            if (preserveBacklight)
                self->m_monitor.backlight = prev.backlight;
            else if (polled.backlight > 0)
                self->m_lastKnownBacklight = polled.backlight;

            if (preserveVolume)
            {
                self->m_monitor.volume = prev.volume;
                self->m_monitor.muted = prev.muted;
            }
            else
            {
                self->m_lastKnownVolume = polled.volume;
            }
            if (needDeploy && deployedOk) self->m_jarReady = true;
        }
        else
        {
            if (needDeploy && deployedOk) self->m_jarReady = true;
        }
        self->m_polling = false;
        self->Notify();
    });
}

void AppState::DeviceChanged()
{
    ++m_connection;
    m_backlightWrites.Reset();
    ++m_sourceRevision;
    StopBluetooth();
    auto mode = Config::Mode();
    m_lan = (mode == Config::ConnectionMode::Lan);
    m_bluetooth = (mode == Config::ConnectionMode::Bluetooth);
    if (m_volumeQueue) m_volumeQueue->Cancel();
    ++m_volumeRevision;
    ++m_paramWriteRevision;
    m_paramHoldUntil.clear();
    m_volumeAccelerator.Reset();
    m_online = false;
    m_adbMissing = false;
    m_configured = m_bluetooth
        || (m_lan && Config::LanAddress().has_value())
        || (!IsCompanion() && Config::DeviceAddress().has_value());
    m_jarReady = false;
    m_lastKnownVolume = m_lastKnownBacklight = -1;
    m_monitor = {};
    m_bleStatus = Ble::Status::Waiting;
    m_bleError = Ble::Error::None;
    CancelDrags();
    m_volumeHoldUntil = m_backlightHoldUntil = {};
    Notify();
    Refresh();
}

// MARK: Input Source & Volume & Backlight

void AppState::SwitchSource(int sourceId)
{
    if (!GPro::IsValidSource(sourceId)) return;
    if (!m_online) return;
    m_monitor.source = sourceId;
    HoldParam("source", std::chrono::milliseconds(3000));
    auto revision=m_sourceRevision;
    Notify();
    if (IsCompanion())
    {
        auto weak = weak_from_this();
        SendBluetooth(Ble::Command::Source, sourceId, [weak, sourceId, revision](auto reply) {
            auto self = weak.lock();
            if (!self || !self->m_online || !reply || revision!=self->m_sourceRevision) return;
            if (reply->source) self->m_monitor.source = *reply->source;
            else if (reply->ok) self->m_monitor.source = sourceId;
            self->RefreshBluetooth(false, self->m_bleError, Ble::Command::Source);
        });
        return;
    }
    auto self = shared_from_this();
    auto connection = m_connection.load();
    auto initialSnap = m_monitor;
    std::thread([self, initialSnap, sourceId, connection, revision]() mutable {
        if (connection != self->m_connection) return;
        if (!Adb::Connect()) return;
        Device::SwitchSource(sourceId);
        std::this_thread::sleep_for(std::chrono::milliseconds(900));
        Device::QueryQuickStateAdb(initialSnap);
        self->Post([self, st = initialSnap, sourceId, connection, revision] {
            if (connection != self->m_connection || revision!=self->m_sourceRevision) return;
            self->m_monitor.source = GPro::IsValidSource(st.source) ? st.source : sourceId;
            self->Notify();
        });
    }).detach();
}

void AppState::BeginVolumeDrag()
{
    m_draggingVolume = true;
    ++m_volumeRevision;
    if (m_volumeQueue) m_volumeQueue->Cancel();
    if (IsCompanion()) CancelBluetoothVolume();
    m_volumeHoldUntil = std::chrono::steady_clock::time_point::max();
}

void AppState::SetVolume(int target)
{
    m_draggingVolume = false;
    m_volumeAccelerator.Reset();
    m_volumeHoldUntil = std::chrono::steady_clock::now() + kVolumeHoldAfterRelease;
    ApplyVolume(target);
}

void AppState::HandleVolumeKey(VolumeKeyAction action)
{
    if (!CanCaptureVolumeKeys()) return;
    if (action.key == VolumeKey::Mute)
    {
        m_volumeAccelerator.Reset();
        ToggleMute();
    }
    else
    {
        int direction = action.key == VolumeKey::Up ? 1 : -1;
        double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        auto step = m_volumeAccelerator.Next(direction, action.repeat, now);
        if (!step) return;
        int current = (!IsCompanion() && m_monitor.muted) ? m_restoreVolume : m_lastKnownVolume;
        ApplyVolume(current + direction * *step, std::chrono::milliseconds(350));
    }
    ShowVolumeHud();
}

void AppState::ApplyVolume(int target, std::chrono::milliseconds debounce)
{
    if (m_lastKnownVolume < 0) return;
    int maximum = std::max(1, m_monitor.volumeMax);
    int predicted = std::clamp(target, 0, maximum);
    if (IsCompanion())
    {
        if (!m_online) return;
        bool unmute = m_monitor.muted && (predicted > 0 || (debounce.count() && target > m_lastKnownVolume));
        if (predicted == m_lastKnownVolume && !unmute && !(m_monitor.muted && !debounce.count())) return;
        if (unmute) m_monitor.muted = false;
        m_lastKnownVolume = predicted;
        m_monitor.volume = predicted;
        m_pendingBleVolume = predicted;
        m_bleVolumeDue = CompanionVolumeDeadline(m_bleVolumeDue, Ble::Client::Clock::now(), debounce);
        ++m_bleAudioRevision;
        FlushBluetoothVolume();
        if (OnBluetoothDeadlineChanged) OnBluetoothDeadlineChanged();
        Notify();
        return;
    }
    m_monitor.muted = false;
    m_lastKnownVolume = predicted;
    m_monitor.volume = predicted;
    m_volumeHoldUntil = std::chrono::steady_clock::now() + kVolumeHoldAfterApply;
    EnqueueVolume(predicted, debounce);
    Notify();
}

void AppState::EnqueueVolume(int target, std::chrono::milliseconds debounce)
{
    if (!m_volumeQueue)
    {
        auto weak = weak_from_this();
        auto dispatch = m_dispatch;
        m_volumeQueue = std::make_unique<VolumeSyncQueue>(VolumeSyncBackend{
            [](int value) { VolDirect::Set(value); },
            []() -> std::optional<int> {
                auto result = Device::QueryVolume();
                return result ? std::optional<int>(result->first) : std::nullopt;
            },
            [](int delta) {
                if (delta == 0) return;
                std::wstring command = L"input keyevent";
                for (int i = 0; i < std::min(std::abs(delta), 200); ++i)
                    command += delta > 0 ? L" 24" : L" 25";
                Adb::Exec({ L"shell", command }, 15000);
            }
        }, [weak, dispatch](uint64_t generation, std::optional<int> corrected) {
            dispatch([weak, generation, corrected] {
                auto self = weak.lock();
                if (!self || self->IsCompanion() || !self->m_volumeQueue->IsCurrent(generation) || self->m_draggingVolume) return;
                if (corrected)
                {
                    self->m_lastKnownVolume = *corrected;
                    self->m_monitor.volume = *corrected;
                    if (*corrected > 0) self->m_monitor.muted = false;
                }
                self->m_volumeHoldUntil = std::chrono::steady_clock::now() + kVolumeHoldAfterRelease;
                self->Notify();
            });
        });
    }
    ++m_volumeRevision;
    m_volumeQueue->Enqueue(target, debounce);
}

void AppState::BeginBacklightDrag()
{
    m_draggingBacklight = true;
    m_backlightHoldUntil = std::chrono::steady_clock::time_point::max();
}

void AppState::SetBacklight(int target)
{
    m_draggingBacklight = false;
    m_backlightHoldUntil = std::chrono::steady_clock::now() + kBacklightHoldAfterSet;
    int predicted = std::clamp(target, 1, 100);
    if (IsCompanion())
    {
        if (!m_online) return;
        auto revision = ++m_bleBacklightRevision;
        m_bleBacklightInFlight = true;
        m_monitor.backlight = predicted;
        SendBluetooth(Ble::Command::Backlight, predicted, [this, revision](auto response) {
            if (revision != m_bleBacklightRevision) return;
            if (response && response->backlight) m_lastKnownBacklight = *response->backlight;
            m_bleBacklightInFlight = false;
            if (!m_draggingBacklight && m_lastKnownBacklight > 0) m_monitor.backlight = m_lastKnownBacklight;
        });
        Notify();
        return;
    }
    if (!m_online) return;
    ++m_paramWriteRevision;
    m_lastKnownBacklight = predicted;
    m_monitor.backlight = predicted;
    Notify();
    if (auto job=m_backlightWrites.Submit(predicted)) WriteBacklight(*job);
}

void AppState::WriteBacklight(LatestWrite::Job job)
{
    auto self=shared_from_this();
    auto connection=m_connection.load();
    bool needDeploy=!m_jarReady;
    auto complete=[self,job,connection](bool ok,bool deployed) {
        if (connection!=self->m_connection) return;
        if (deployed) self->m_jarReady=true;
        auto current=self->m_backlightWrites.Current(job);
        auto next=self->m_backlightWrites.Finish(job);
        if (next) self->WriteBacklight(*next);
        else if (!ok && current) {
            self->m_backlightHoldUntil={};
            Log::Line(L"ADB brightness failed, refreshing from monitor");
            self->Refresh(true);
        }
    };
    try {
        std::thread([self,job,connection,needDeploy,complete] {
            bool ok=false,deployed=false;
            try {
                if(connection==self->m_connection && needDeploy) deployed=Mtk::DeployAllJars();
                if(connection==self->m_connection) ok=Mtk::SetBacklight(job.value);
                if(!ok && connection==self->m_connection && Mtk::DeployAllJars()){
                    deployed=true;
                    if(connection==self->m_connection) ok=Mtk::SetBacklight(job.value);
                }
            } catch (...) {ok=false;}
            self->Post([complete,ok,deployed]{complete(ok,deployed);});
        }).detach();
    } catch (...) { complete(false,false); }
}

void AppState::ToggleMute()
{
    if (m_lastKnownVolume < 0) return;
    m_volumeAccelerator.Reset();
    if (IsCompanion())
    {
        if (!m_online) return;
        CancelBluetoothVolume();
        m_monitor.muted = !m_monitor.muted;
        ++m_bleAudioRevision;
        ++m_bleMutePending;
        SendBluetooth(Ble::Command::Mute, 0, [this](auto reply) {
            --m_bleMutePending;
            RecordBluetoothAudio(reply);
            ReconcileBluetoothAudio();
        });
        Notify();
        return;
    }
    m_monitor.muted = !m_monitor.muted;
    if (m_monitor.muted) m_restoreVolume = std::max(1, m_lastKnownVolume);
    int target = m_monitor.muted ? 0 : std::min(m_restoreVolume, std::max(1, m_monitor.volumeMax));
    m_lastKnownVolume = target;
    m_monitor.volume = target;
    m_volumeHoldUntil = std::chrono::steady_clock::now() + kVolumeHoldAfterRelease;
    EnqueueVolume(target, {});
    Notify();
}

// MARK: Extended Monitor Controls

void AppState::SetParam(std::string const& key, int value)
{
    if (!m_online) return;

    int effectiveVal = value;
    if (key == "picture_mode")
    {
        effectiveVal = GPro::ResolveTargetPictureMode(value, m_monitor.EffectiveHdr());
        m_monitor.pictureMode = effectiveVal;
    }
    else if (key == "local_dimming")
    {
        m_monitor.localDimming = std::clamp(value, 0, 3);
    }
    else if (key == "light_sensor") m_monitor.lightSensor = value ? 1 : 0;
    else if (key == "black_level") m_monitor.blackLevel = std::clamp(value, 0, 100);
    else if (key == "contrast") m_monitor.contrast = std::clamp(value, 0, 100);
    else if (key == "saturation") m_monitor.saturation = std::clamp(value, 0, 100);
    else if (key == "hue") m_monitor.hue = std::clamp(value, 0, 100);
    else if (key == "sharpness") m_monitor.sharpness = std::clamp(value, 0, 100);
    else if (key == "color_temp") m_monitor.colorTemp = value;
    else if (key == "hdr_tone_mapping") m_monitor.hdrToneMapping = std::clamp(value, 0, 3);
    else if (key == "dynamic_definition") m_monitor.dynamicDefinition = value ? 1 : 0;
    else if (key == "black_stretch") m_monitor.blackStretch = std::clamp(value, 0, 3);
    else if (key == "memc") m_monitor.memc = std::clamp(value, 0, 4);
    else if (key == "response_time") m_monitor.responseTime = std::clamp(value, 1, 3);
    else if (key == "gamut") m_monitor.gamut = std::clamp(value, 0, 7);
    else if (key == "freesync") m_monitor.freesync = value ? 1 : 0;
    else if (key == "mode_320") m_monitor.mode320 = value ? 1 : 0;
    else if (key == "crosshair") m_monitor.crosshair = std::clamp(value, 0, 5);
    else if (key == "dynamic_crosshair") m_monitor.dynamicCrosshair = value ? 1 : 0;
    else if (key == "sniper_scope") m_monitor.sniperScope = value;
    else if (key == "sniper_night") m_monitor.sniperNight = value ? 1 : 0;
    else if (key == "fps_counter") m_monitor.fpsCounter = std::clamp(value, 0, 2);
    else if (key == "fps_counter_legacy") m_monitor.fpsCounterLegacy = value ? 1 : 0;
    else if (key == "stopwatch") m_monitor.stopwatch = value ? 1 : 0;
    else if (key == "game_timer") m_monitor.gameTimer = value;
    else if (key == "sound_output") m_monitor.soundOutput = value;

    HoldParam(key);
    Notify();

    if (IsCompanion())
    {
        auto line = Ble::SetParamLine(key, effectiveVal);
        if (!line) return;
        SendBluetoothRaw(Ble::Command::Set, std::move(*line), [this, key](auto reply) {
            if (reply && reply->ok && key == "picture_mode")
                RefreshBluetooth(true);
        });
    }
    else
    {
        auto self = shared_from_this();
        auto snapState = m_monitor;
        auto connection = m_connection.load();
        std::thread([self, key, effectiveVal, snapState, connection] {
            if (connection != self->m_connection) return;
            bool ok = Device::SetParamAdb(key, effectiveVal, snapState);
            if (ok && key == "picture_mode")
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                self->Post([self] { self->RefreshFull(); });
            }
        }).detach();
    }
}

void AppState::SetColorGains(int r, int g, int b)
{
    if (!m_online) return;
    m_monitor.colorTemp = 3;
    m_monitor.redGain = std::clamp(r, 524, 1524);
    m_monitor.greenGain = std::clamp(g, 524, 1524);
    m_monitor.blueGain = std::clamp(b, 524, 1524);
    HoldParam("color_temp");
    HoldParam("color_gains");
    Notify();

    if (IsCompanion())
    {
        if (auto line = Ble::ColorGainsLine(m_monitor.redGain, m_monitor.greenGain, m_monitor.blueGain))
            SendBluetoothRaw(Ble::Command::ColorGains, std::move(*line), {});
    }
    else
    {
        auto self = shared_from_this();
        auto connection = m_connection.load();
        int cr = m_monitor.redGain, cg = m_monitor.greenGain, cb = m_monitor.blueGain;
        std::thread([self, cr, cg, cb, connection] {
            if (connection != self->m_connection) return;
            Mtk::SetColorGains(cr, cg, cb);
        }).detach();
    }
}

void AppState::SetScreenLight(int mode, int brightness, int colorTemp, int colorValue)
{
    if (!m_online) return;
    m_monitor.lightMode = std::clamp(mode, 0, 4);
    m_monitor.lightBrightness = std::clamp(brightness, 0, 14);
    m_monitor.lightTemp = std::clamp(colorTemp, 0, 2);
    m_monitor.lightColor = std::clamp(colorValue, 0, 4);
    HoldParam("screen_light");
    Notify();

    if (IsCompanion())
    {
        if (auto line = Ble::LightLine(m_monitor.lightMode, m_monitor.lightBrightness, m_monitor.lightTemp, m_monitor.lightColor))
            SendBluetoothRaw(Ble::Command::Light, std::move(*line), {});
    }
    else
    {
        auto self = shared_from_this();
        auto connection = m_connection.load();
        int m = m_monitor.lightMode, br = m_monitor.lightBrightness, ct = m_monitor.lightTemp, cv = m_monitor.lightColor;
        std::thread([self, m, br, ct, cv, connection] {
            if (connection != self->m_connection) return;
            Mtk::SetScreenLight(m, br, ct, cv);
        }).detach();
    }
}

void AppState::SetBackLight(int mode, int color)
{
    if (!m_online) return;
    m_monitor.backLightMode = std::clamp(mode, 0, 5);
    m_monitor.backLightColor = std::clamp(color, 0, 11);
    HoldParam("back_light");
    Notify();

    if (IsCompanion())
    {
        if (auto line = Ble::BackLightLine(m_monitor.backLightMode, m_monitor.backLightColor))
            SendBluetoothRaw(Ble::Command::Atmos, std::move(*line), {});
    }
    else
    {
        auto self = shared_from_this();
        auto connection = m_connection.load();
        int m = m_monitor.backLightMode, c = m_monitor.backLightColor;
        std::thread([self, m, c, connection] {
            if (connection != self->m_connection) return;
            Mtk::SetBackLight(m, c);
        }).detach();
    }
}

void AppState::SendRemoteKey(std::string const& keycode)
{
    if (!m_online) return;
    if (IsCompanion())
    {
        if (auto line = Ble::KeyLine(keycode))
            SendBluetoothRaw(Ble::Command::Key, std::move(*line), {});
    }
    else
    {
        auto self = shared_from_this();
        auto connection = m_connection.load();
        std::thread([self, keycode, connection] {
            if (connection != self->m_connection) return;
            Device::SendKeyAdb(keycode);
        }).detach();
    }
}

void AppState::ResetPictureMode()
{
    if (!m_online) return;
    if (IsCompanion())
    {
        SendBluetooth(Ble::Command::ResetPic, 0, [this](auto) { RefreshBluetooth(true); });
    }
    else
    {
        auto self = shared_from_this();
        auto connection = m_connection.load();
        std::thread([self, connection] {
            if (connection != self->m_connection) return;
            Device::ResetPictureModeAdb();
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            self->Post([self] { self->RefreshFull(); });
        }).detach();
    }
}

// MARK: Preset Group Switching & Management

void AppState::ApplyPresetById(std::string const& id, bool showHud)
{
    auto const* preset = m_presets.FindById(id);
    if (!preset) return;

    uint64_t gen = ++m_presetApplyGeneration;
    bool currentHdr = m_monitor.EffectiveHdr();
    if (m_presets.ActivePresetId().empty())
    {
        m_presets.CaptureBaselineIfUnset(m_monitor, currentHdr);
    }
    m_presets.SetActivePresetId(id);

    bool wantsSystemHdrToggle =
        preset->systemHdr == GPro::SystemHdrAction::ForceHdr ||
        preset->systemHdr == GPro::SystemHdrAction::ForceSdr;
    bool desiredHdr = wantsSystemHdrToggle
        ? (preset->systemHdr == GPro::SystemHdrAction::ForceHdr)
        : currentHdr;

    auto payload = GPro::ComposePresetPayload(*preset, desiredHdr);
    std::string presetName = preset->name;
    PersistPresets();

    // Separate display-link / EDID-changing keys (source, mode_320, freesync).
    // Windows stores HDR on/off independently per EDID (e.g., 1080p@320Hz vs 4K@160Hz),
    // and toggling 320Hz triggers an EDID switch + HPD reconnect. If we toggle Windows HDR
    // *before* changing 320Hz, Windows writes HDR onto the OLD EDID and then restores the
    // NEW EDID's old HDR state after HPD. Always switch EDID/sync first, wait for Windows
    // HPD to settle, then toggle Windows HDR on the new EDID, then apply picture params.
    std::map<std::string, int> linkPayload;
    std::map<std::string, int> remainingPayload;
    bool willChangeLink = false;
    bool mode320Changing = false;
    for (auto const& [k, v] : payload)
    {
        if (k == "source" || k == "mode_320" || k == "freesync")
        {
            linkPayload[k] = v;
            bool differs = !m_monitor.fullStateLoaded;
            if (!differs)
            {
                if (k == "source") differs = (v != m_monitor.source);
                else if (k == "mode_320") differs = (v != m_monitor.mode320);
                else if (k == "freesync") differs = (v != m_monitor.freesync);
            }
            if (differs)
            {
                willChangeLink = true;
                if (k == "mode_320") mode320Changing = true;
            }
        }
        else
        {
            remainingPayload[k] = v;
        }
    }

    if (wantsSystemHdrToggle && willChangeLink && m_online)
    {
        auto configuredDisplayId = Config::HdrTargetDisplayId();
        auto preDisplays = HdrMonitor::EnumerateDisplays();
        auto preTarget = HdrMonitor::ResolveTargetDisplay(preDisplays, configuredDisplayId);
        int prevW = preTarget ? preTarget->width : 0;
        int prevH = preTarget ? preTarget->height : 0;
        int prevHz = preTarget ? preTarget->refreshHz : 0;

        m_hdrAutoFollowSuppressUntil = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        if (auto it = linkPayload.find("source"); it != linkPayload.end()) { m_monitor.source = it->second; HoldParam("source", std::chrono::seconds(5)); }
        if (auto it = linkPayload.find("mode_320"); it != linkPayload.end()) { m_monitor.mode320 = it->second; HoldParam("mode_320", std::chrono::seconds(5)); }
        if (auto it = linkPayload.find("freesync"); it != linkPayload.end()) { m_monitor.freesync = it->second; HoldParam("freesync", std::chrono::seconds(5)); }

        if (showHud)
            ShowActionHud(L"预设组 · " + Config::Utf8ToWide(presetName),
                L"正在切换刷新率/同步模式，随后联动系统 HDR…");

        auto self = shared_from_this();
        auto connection = m_connection.load();

        auto runPostLinkPhase = [self, remainingPayload = std::move(remainingPayload), presetName = std::move(presetName),
            desiredHdr, showHud, connection, gen, configuredDisplayId = std::move(configuredDisplayId),
            prevW, prevH, prevHz, mode320Changing]() mutable
        {
            auto cancelled = [&] {
                return gen != self->m_presetApplyGeneration.load() || connection != self->m_connection.load();
            };

            // Phase 2a: Wait for Windows HPD / EDID switch to settle
            auto start = std::chrono::steady_clock::now();
            bool sawDisconnect = false;
            bool sawModeChange = false;
            constexpr int kMaxWaitMs = 4500;
            while (!cancelled())
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                if (cancelled()) return;

                auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();

                auto displays = HdrMonitor::EnumerateDisplays();
                auto target = HdrMonitor::ResolveTargetDisplay(displays, configuredDisplayId);
                if (!target || target->deviceName.empty())
                {
                    sawDisconnect = true;
                    if (elapsedMs >= kMaxWaitMs) break;
                    continue;
                }

                if (prevW > 0 && prevH > 0 &&
                    (target->width != prevW || target->height != prevH || std::abs(target->refreshHz - prevHz) > 5))
                {
                    sawModeChange = true;
                }

                bool ready = false;
                if (sawModeChange)
                    ready = true;
                else if (sawDisconnect && elapsedMs >= 1200)
                    ready = true;
                else if (!mode320Changing && elapsedMs >= 1800)
                    ready = true;
                else if (elapsedMs >= kMaxWaitMs)
                    ready = true;

                if (ready)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(400));
                    break;
                }
            }
            if (cancelled()) return;

            // Phase 2b: Apply Windows HDR on the NEW EDID (retry briefly if CCD is still settling)
            bool toggledHdr = false;
            bool hdrMatchedOrChanged = false;
            for (int attempt = 0; attempt < 4 && !cancelled(); ++attempt)
            {
                auto displays = HdrMonitor::EnumerateDisplays();
                auto target = HdrMonitor::ResolveTargetDisplay(displays, configuredDisplayId);
                if (target && !target->deviceName.empty())
                {
                    auto res = HdrMonitor::SetWindowsHdrEnabled(desiredHdr, target->deviceName);
                    if (res == HdrMonitor::HdrToggleResult::Changed)
                    {
                        toggledHdr = true;
                        hdrMatchedOrChanged = true;
                        Log::Line(L"Preset toggled Windows HDR (post-EDID) on " + target->deviceName + (desiredHdr ? L" -> HDR" : L" -> SDR"));
                        break;
                    }
                    if (res == HdrMonitor::HdrToggleResult::AlreadyMatched)
                    {
                        hdrMatchedOrChanged = true;
                        Log::Line(L"Preset Windows HDR already matched on new EDID (" + target->deviceName + (desiredHdr ? L": HDR)" : L": SDR)"));
                        break;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(400));
            }
            if (cancelled()) return;

            std::this_thread::sleep_for(std::chrono::milliseconds(toggledHdr ? 900 : 250));
            if (cancelled()) return;

            // Phase 3: Apply remaining picture/game/light/audio parameters on UI thread
            self->Post([self, remainingPayload = std::move(remainingPayload), presetName = std::move(presetName),
                desiredHdr, showHud, connection, gen, hdrMatchedOrChanged] {
                if (gen != self->m_presetApplyGeneration.load() || connection != self->m_connection.load()) return;
                self->m_hdrAutoFollowSuppressUntil = std::chrono::steady_clock::now() + std::chrono::seconds(4);
                if (hdrMatchedOrChanged)
                {
                    self->m_lastWindowsHdr = desiredHdr;
                    self->m_monitor.windowsHdr = desiredHdr;
                }
                if (!remainingPayload.empty())
                    self->ApplyPresetPayload(remainingPayload, presetName, desiredHdr, showHud);
                else if (self->IsCompanion())
                    self->RefreshBluetooth(true);
                else
                    self->RefreshFull();
            });
        };

        // Phase 1: Send EDID/sync changes to the monitor first
        if (IsCompanion())
        {
            auto json = GPro::SerializePayloadJson(linkPayload);
            auto line = Ble::PresetLine(json);
            if (line)
            {
                SendBluetoothRaw(Ble::Command::Preset, std::move(*line), [self, runPostLinkPhase = std::move(runPostLinkPhase), connection, gen](auto reply) mutable {
                    if (gen != self->m_presetApplyGeneration.load() || connection != self->m_connection.load()) return;
                    if (reply && reply->ok)
                        self->ApplyBluetoothState(*reply);
                    std::thread(std::move(runPostLinkPhase)).detach();
                });
                return;
            }
        }
        else
        {
            auto snapState = m_monitor;
            std::thread([linkPayload = std::move(linkPayload), snapState, runPostLinkPhase = std::move(runPostLinkPhase), self, connection, gen]() mutable {
                if (gen != self->m_presetApplyGeneration.load() || connection != self->m_connection.load()) return;
                Device::ApplyPresetAdb(linkPayload, snapState);
                runPostLinkPhase();
            }).detach();
            return;
        }
    }

    // Standard path (no EDID/sync change, or systemHdr == Keep)
    bool toggledSystemHdr = false;
    if (wantsSystemHdrToggle)
    {
        auto displays = HdrMonitor::EnumerateDisplays();
        auto target = HdrMonitor::ResolveTargetDisplay(displays, Config::HdrTargetDisplayId());
        if (target && !target->deviceName.empty())
        {
            auto actualWinHdr = HdrMonitor::QueryWindowsHdrEnabled(target->deviceName);
            if (!actualWinHdr || *actualWinHdr != desiredHdr)
            {
                auto res = HdrMonitor::SetWindowsHdrEnabled(desiredHdr, target->deviceName);
                if (res == HdrMonitor::HdrToggleResult::Changed)
                {
                    toggledSystemHdr = true;
                    m_hdrAutoFollowSuppressUntil = std::chrono::steady_clock::now() + std::chrono::seconds(4);
                    m_lastWindowsHdr = desiredHdr;
                    m_monitor.windowsHdr = desiredHdr;
                    Log::Line(L"Preset toggled Windows HDR on " + target->deviceName + (desiredHdr ? L" -> HDR" : L" -> SDR"));
                }
                else if (res == HdrMonitor::HdrToggleResult::AlreadyMatched)
                {
                    m_lastWindowsHdr = desiredHdr;
                    m_monitor.windowsHdr = desiredHdr;
                }
            }
        }
        else
        {
            Log::Line(L"Skipped Windows HDR toggle: multiple displays detected and no unique Redmi/Xiaomi monitor selected in Settings");
        }
    }

    if (toggledSystemHdr)
    {
        if (showHud)
            ShowActionHud(L"预设组 · " + Config::Utf8ToWide(presetName),
                desiredHdr ? L"已开启系统 HDR，正在应用 HDR 画面参数…" : L"已关闭系统 HDR，正在应用 SDR 画面参数…");
        auto self = shared_from_this();
        auto connection = m_connection.load();
        std::thread([self, payload = std::move(payload), presetName = std::move(presetName), desiredHdr, showHud, connection, gen] {
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
            self->Post([self, payload, presetName, desiredHdr, showHud, connection, gen] {
                if (gen != self->m_presetApplyGeneration.load() || connection != self->m_connection.load()) return;
                self->ApplyPresetPayload(payload, presetName, desiredHdr, showHud);
            });
        }).detach();
        return;
    }

    ApplyPresetPayload(payload, presetName, desiredHdr, showHud);
}

void AppState::CyclePreset()
{
    auto nextId = m_presets.NextPresetId();
    if (!nextId.empty()) ApplyPresetById(nextId, true);
}

void AppState::RestoreBaseline()
{
    auto const& base = m_presets.Baseline();
    m_presets.SetActivePresetId("");
    if (!base)
    {
        PersistPresets();
        return;
    }
    bool isHdr = m_monitor.EffectiveHdr();
    auto payload = GPro::ComposePresetPayload(*base, isHdr);
    m_presets.ClearBaseline();
    PersistPresets();
    ApplyPresetPayload(payload, "已还原无预设状态", isHdr, true);
}

void AppState::ApplyPresetPayload(
    std::map<std::string, int> const& payload,
    std::string const& presetName,
    bool isHdr,
    bool showHud)
{
    if (showHud)
    {
        std::wstring title = L"预设组 · " + Config::Utf8ToWide(presetName);
        std::wstring sub = isHdr ? L"HDR 槽位 · 共 " + std::to_wstring(payload.size()) + L" 项参数"
                                 : L"SDR 槽位 · 共 " + std::to_wstring(payload.size()) + L" 项参数";
        ShowActionHud(title, sub);
    }
    if (!m_online || payload.empty()) return;

    Log::Line(L"Applying preset: " + Config::Utf8ToWide(presetName) + (isHdr ? L" [HDR]" : L" [SDR]"));

    if (IsCompanion())
    {
        auto json = GPro::SerializePayloadJson(payload);
        auto line = Ble::PresetLine(json);
        if (!line) return;
        SendBluetoothRaw(Ble::Command::Preset, std::move(*line), [this](auto reply) {
            if (reply && reply->ok)
            {
                ApplyBluetoothState(*reply);
                RefreshBluetooth(true);
            }
        });
    }
    else
    {
        auto self = shared_from_this();
        auto snapState = m_monitor;
        auto connection = m_connection.load();
        std::thread([self, payload, snapState, connection] {
            if (connection != self->m_connection) return;
            Device::ApplyPresetAdb(payload, snapState);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            self->Post([self,connection] { if (connection==self->m_connection) self->RefreshFull(); });
        }).detach();
    }
}

void AppState::CaptureNewPreset(std::string const& name)
{
    bool isHdr = m_monitor.EffectiveHdr();
    GPro::PresetOptions opts{ true, true, true, true, false, false };
    auto id = m_presets.CreateFromSnapshot(name, m_monitor, isHdr, opts);
    m_presets.SetActivePresetId(id);
    PersistPresets();
    ShowActionHud(L"已保存新预设", Config::Utf8ToWide(m_presets.FindById(id)->name) + (isHdr ? L" (HDR)" : L" (SDR)"));
}

void AppState::UpdatePresetSlot(std::string const& id)
{
    bool isHdr = m_monitor.EffectiveHdr();
    if (!m_presets.UpdateSlotFromSnapshot(id, m_monitor, isHdr)) return;
    PersistPresets();
    if (auto const* p = m_presets.FindById(id))
    {
        ShowActionHud(L"已更新预设快照", Config::Utf8ToWide(p->name) + (isHdr ? L" (HDR 槽位)" : L" (SDR 槽位)"));
    }
}

void AppState::ReplacePresetsFromJson(std::string const& jsonText)
{
    if (m_presets.LoadFromJson(jsonText))
    {
        PersistPresets();
    }
}

// MARK: LAN ADB Scan & ADB Guardian

void AppState::StartLanScan()
{
    if (m_scanningLan) return;
    m_scanningLan = true;
    Notify();
    auto self = shared_from_this();
    std::thread([self] {
        auto found = NetworkScan::ScanLanAdbDevices(130);
        std::ostringstream os;
        os << "[";
        for (size_t i = 0; i < found.size(); ++i)
        {
            if (i > 0) os << ",";
            os << "{\"ip\":\"" << EscapeSimpleJson(Config::WideToUtf8(found[i].ip))
               << "\",\"model\":\"" << EscapeSimpleJson(Config::WideToUtf8(found[i].model)) << "\"}";
        }
        os << "]";
        std::string json = os.str();
        self->Post([self, json] {
            self->m_scanResultsJson = json;
            self->m_scanningLan = false;
            self->Notify();
        });
    }).detach();
}

void AppState::StartLanDiscovery()
{
    if (m_scanningLan) return;
    m_scanningLan = true;
    Notify();
    auto self = shared_from_this();
    std::thread([self] {
        auto found = Lan::DiscoverMonitors(1000);
        std::ostringstream os;
        os << "[";
        for (size_t i = 0; i < found.size(); ++i)
        {
            if (i > 0) os << ",";
            os << "{\"ip\":\"" << EscapeSimpleJson(Config::WideToUtf8(found[i].ip))
               << "\",\"port\":" << found[i].port
               << ",\"kind\":\"lan\""
               << ",\"model\":\"" << EscapeSimpleJson(Config::WideToUtf8(found[i].model)) << "\"}";
        }
        os << "]";
        std::string json = os.str();
        self->Post([self, json] {
            self->m_scanResultsJson = json;
            self->m_scanningLan = false;
            self->Notify();
        });
    }).detach();
}

void AppState::InstallCompanionApp(std::wstring const& adbAddress)
{
    if (m_installingCompanion) return;
    auto normalizedAdb = Config::Normalize(adbAddress);
    if (!normalizedAdb)
    {
        m_installStatus = L"安装失败：请输入有效的显示器 IP 地址";
        Notify();
        return;
    }

    // Save ADB address so Adb::Connect() targets this monitor
    Config::SetDeviceAddress(normalizedAdb);

    // Generate a strong random token if still using default/empty token
    std::wstring token = Config::BleToken();
    if (token.empty() || token == L"GProControlBLE")
        token = Device::GenerateRandomToken(10);

    if (token.empty())
    {
        m_installStatus = L"无法生成安全配对码，安装已取消";
        Notify();
        return;
    }
    m_installingCompanion = true;
    m_installStatus = L"正在准备通过 ADB 安装伴侣 App…";
    Notify();

    auto self = shared_from_this();
    std::thread([self, normalizedAdb = *normalizedAdb, token] {
        std::wstring error;
        bool ok = Device::InstallCompanionApp(
            normalizedAdb,
            token,
            [self](std::wstring const& step) {
                self->Post([self, step] {
                    self->m_installStatus = step;
                    self->Notify();
                });
            },
            error);

        if (ok)
        {
            // Give the freshly started companion service a moment to open port 27892
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        }

        self->Post([self, ok, normalizedAdb, token, error] {
            self->m_installingCompanion = false;
            if (ok)
            {
                auto colon = normalizedAdb.find(L':');
                std::wstring host = colon == std::wstring::npos ? normalizedAdb : normalizedAdb.substr(0, colon);
                if (!Config::SetBleToken(token) || !Config::SetLanAddress(host + L":27892") ||
                    (Config::Mode() == Config::ConnectionMode::Adb && !Config::SetMode(Config::ConnectionMode::Lan)))
                {
                    self->m_installStatus = L"显示器已配置，本机保存失败，请从显示器查看配对码";
                    self->Notify();
                    return;
                }
                self->m_installStatus = L"已安装并写入配对码，连接状态请看面板";
                self->ShowActionHud(L"伴侣 App 已安装", L"等待设备连接");
                self->DeviceChanged();
            }
            else
            {
                self->m_installStatus = L"安装失败：" + error;
                self->ShowActionHud(L"伴侣 App 安装失败", error);
                self->Notify();
            }
        });
    }).detach();
}

// MARK: LAN & Bluetooth Companion Internals

void AppState::StartLan()
{
    auto addr = Config::LanAddress();
    if (!addr || addr->empty())
    {
        m_configured = false;
        BluetoothStatus(Ble::Status::Waiting);
        return;
    }
    m_configured = true;
    if (!m_lanClient)
    {
        auto weak = weak_from_this();
        m_lanClient = std::make_shared<Lan::Client>(m_dispatch);
        m_lanClient->OnStatus = [weak](auto status) {
            if (auto self = weak.lock()) self->BluetoothStatus(status);
        };
        m_lanClient->OnState = [weak](auto const& reply) {
            if (auto self = weak.lock()) { self->ApplyBluetoothState(reply); self->Notify(); }
        };
    }
    m_lanClient->Start(*addr, Config::BleToken());
}

void AppState::StopLan()
{
    if (auto lan = std::exchange(m_lanClient, nullptr))
    {
        lan->OnStatus = {};
        lan->OnState = {};
        lan->Stop();
    }
}

void AppState::StartBluetooth()
{
    if (!m_ble)
    {
        auto weak = weak_from_this();
        m_ble = std::make_shared<Ble::Client>(m_dispatch);
        m_ble->OnDeadlineChanged = [weak] {
            if (auto self = weak.lock(); self && self->OnBluetoothDeadlineChanged) self->OnBluetoothDeadlineChanged();
        };
        m_ble->OnStatus = [weak](auto status) {
            if (auto self = weak.lock()) self->BluetoothStatus(status);
        };
        m_ble->OnRemember = [](auto peer) { Config::RememberBlePeer({ peer.address, peer.addressType }); };
        m_ble->OnState = [weak](auto const& reply) {
            if (auto self = weak.lock()) { self->ApplyBluetoothState(reply); self->Notify(); }
        };
    }
    auto remembered = Config::RememberedBlePeer();
    m_ble->Start(Config::BleToken(), remembered ? std::optional<Ble::Peer>({ remembered->address, remembered->type }) : std::nullopt);
}

void AppState::StopBluetooth()
{
    ++m_companionSession;
    m_fullRefreshPending=false;
    StopLan();
    if (auto ble = std::exchange(m_ble, nullptr))
    {
        m_online = false;
        ble->OnStatus = {};
        ble->OnState = {};
        ble->OnRemember = {};
        ble->Stop();
        ble->OnDeadlineChanged = {};
    }
    m_online = false;
    m_bleVolumeInFlight = m_bleStateInFlight = m_bleBacklightInFlight = false;
    m_bleMutePending = 0;
    m_confirmedBleVolume.reset();
    m_confirmedBleMuted = false;
    CancelBluetoothVolume();
}

void AppState::BluetoothStatus(Ble::Status status)
{
    Log::Line(std::wstring(m_lan ? L"LAN: " : L"BLE: ") + Ble::StatusText(status));
    m_bleStatus = status;
    m_bleError = Ble::Error::None;
    m_online = status == Ble::Status::Ready;
    if (m_online) RefreshBluetooth(true);
    else
    {
        ++m_companionSession;
        m_fullRefreshPending=false;
        CancelBluetoothVolume();
        m_bleVolumeInFlight = m_bleStateInFlight = m_bleBacklightInFlight = false;
        m_bleMutePending = 0;
        m_confirmedBleVolume.reset();
        m_confirmedBleMuted = false;
        m_paramHoldUntil.clear();
        m_monitor = {};
        m_lastKnownVolume = m_lastKnownBacklight = -1;
        CancelDrags();
        m_volumeAccelerator.Reset();
    }
    Notify();
}

void AppState::SendBluetooth(Ble::Command command, int value, Ble::Client::Completion completion)
{
    auto wrapped = [this, command, session=m_companionSession, completion = std::move(completion)](auto reply) {
        if (!m_online || session!=m_companionSession) return;
        m_bleError = reply ? reply->error : Ble::Error::Unfinished;
        m_bleCommand = command;
        if (m_bleError != Ble::Error::None)
            Log::Line(std::wstring(m_lan ? L"LAN: " : L"BLE: ") + Ble::Detail(m_bleStatus, m_bleError, command));
        if (completion) completion(reply);
        Notify();
    };
    if (m_lan)
    {
        if (!m_lanClient) return;
        m_lanClient->Send(command, value, std::move(wrapped));
        return;
    }
    if (!m_ble) return;
    m_ble->Send(command, value, std::move(wrapped));
}

void AppState::SendBluetoothRaw(Ble::Command command, std::string line, Ble::Client::Completion completion)
{
    auto wrapped = [this, command, session=m_companionSession, completion = std::move(completion)](auto reply) {
        if (!m_online || session!=m_companionSession) return;
        m_bleError = reply ? reply->error : Ble::Error::Unfinished;
        m_bleCommand = command;
        if (m_bleError != Ble::Error::None)
            Log::Line(std::wstring(m_lan ? L"LAN: " : L"BLE: ") + Ble::Detail(m_bleStatus, m_bleError, command));
        if (completion) completion(reply);
        Notify();
    };
    if (m_lan)
    {
        if (!m_lanClient) return;
        m_lanClient->SendRaw(command, std::move(line), std::move(wrapped));
        return;
    }
    if (!m_ble) return;
    m_ble->SendRaw(command, std::move(line), std::move(wrapped));
}

void AppState::RefreshBluetooth(bool full, Ble::Error retainedError, Ble::Command command)
{
    if (m_bleStateInFlight) { m_fullRefreshPending |= full; return; }
    m_bleStateInFlight = true;
    auto cmd = full ? Ble::Command::FullState : Ble::Command::State;
    SendBluetooth(cmd, 0, [this, retainedError, command](auto reply) {
        m_bleStateInFlight = false;
        if (reply && reply->ok) {
            ApplyBluetoothState(*reply);
            m_bleError = retainedError;
            m_bleCommand = command;
        }
        if (std::exchange(m_fullRefreshPending,false)) RefreshBluetooth(true);
    });
}

void AppState::ApplyBluetoothState(Ble::Response const& response)
{
    auto now = std::chrono::steady_clock::now();
    GPro::MonitorState prev = m_monitor;

    Ble::ApplyResponseToState(response, m_monitor);
    if (response.productModel && !response.productModel->empty()) m_androidProductModel = *response.productModel;
    if (response.deviceCode && !response.deviceCode->empty()) m_androidDeviceCode = *response.deviceCode;
    if (response.marketName && !response.marketName->empty()) m_androidMarketName = *response.marketName;
    if (response.modelId && !response.modelId->empty()) m_androidModelId = *response.modelId;
    UpdateResolvedModel();
    m_monitor.windowsHdr = prev.windowsHdr;
    RestoreHeldParams(prev, now);

    if (response.backlight)
    {
        m_lastKnownBacklight = *response.backlight;
        if (m_draggingBacklight || m_bleBacklightInFlight || now < m_backlightHoldUntil)
            m_monitor.backlight = prev.backlight;
    }

    RecordBluetoothAudio(response);
    if (m_draggingVolume || m_pendingBleVolume || m_bleVolumeInFlight || m_bleMutePending)
    {
        m_monitor.volume = prev.volume;
        m_monitor.muted = prev.muted;
    }
    else
    {
        ReconcileBluetoothAudio();
    }
}

void AppState::RecordBluetoothAudio(std::optional<Ble::Response> const& response)
{
    if (!response) return;
    if (response->volume) m_confirmedBleVolume = response->volume;
    if (response->muted) m_confirmedBleMuted = *response->muted;
}

void AppState::ReconcileBluetoothAudio()
{
    if (m_draggingVolume || m_pendingBleVolume || m_bleVolumeInFlight || m_bleMutePending || !m_confirmedBleVolume) return;
    m_monitor.volume = m_lastKnownVolume = *m_confirmedBleVolume;
    m_monitor.muted = m_confirmedBleMuted;
}

void AppState::FlushBluetoothVolume()
{
    if (!m_online || !m_pendingBleVolume || m_bleVolumeInFlight || Ble::Client::Clock::now() < m_bleVolumeDue) return;
    auto target = *m_pendingBleVolume;
    auto revision = m_bleAudioRevision;
    CancelBluetoothVolume();
    m_bleVolumeInFlight = true;
    SendBluetooth(Ble::Command::Volume, target, [this, revision](auto reply) {
        m_bleVolumeInFlight = false;
        if (revision == m_bleAudioRevision) { RecordBluetoothAudio(reply); ReconcileBluetoothAudio(); }
        FlushBluetoothVolume();
        if (OnBluetoothDeadlineChanged) OnBluetoothDeadlineChanged();
    });
}

void AppState::CancelBluetoothVolume()
{
    m_pendingBleVolume.reset();
    m_bleVolumeDue = Ble::Client::Clock::time_point::max();
    if (OnBluetoothDeadlineChanged) OnBluetoothDeadlineChanged();
}

void AppState::TickBluetooth()
{
    if (m_ble) m_ble->Tick();
    FlushBluetoothVolume();
    if (OnBluetoothDeadlineChanged) OnBluetoothDeadlineChanged();
}

Ble::Client::Clock::time_point AppState::BluetoothDeadline() const
{
    auto due = m_bleVolumeInFlight ? Ble::Client::Clock::time_point::max() : m_bleVolumeDue;
    return m_ble ? std::min(due, m_ble->Deadline()) : due;
}

void AppState::CheckForUpdates(bool manual)
{
    if (m_updateCheckInFlight) return;
    m_updateCheckInFlight = true;
    m_updateBannerVisible = false;
    m_preview = {};
    m_updateStatus = GProUpdate::Status::Checking;
    m_updateMessage = L"正在检查更新...";
    if (manual) Notify();

    auto self = shared_from_this();
    UpdateChecker::FetchLatestReleaseAsync(m_currentVersion, [self, manual](UpdateChecker::Result result) mutable {
        self->Post([self, manual, result = std::move(result)]() mutable {
            self->m_updateCheckInFlight = false;
            if (!result.ok)
            {
                if (manual)
                {
                    self->m_updateStatus = GProUpdate::Status::Failed;
                    self->m_updateMessage = result.error.empty() ? L"检查失败，请检查网络" : result.error;
                    self->Notify();
                }
                else
                {
                    self->m_updateStatus = GProUpdate::Status::Idle;
                    self->m_updateMessage.clear();
                    self->Notify();
                }
                return;
            }

            if (result.release.valid && !result.release.draft && result.release.prerelease &&
                GProUpdate::IsNewerVersion(self->m_currentVersion, result.release.version))
            {
                self->m_preview = result.release;
                self->m_updateStatus = GProUpdate::Status::Available;
                self->m_latestVersion = result.release.version;
                self->m_updateUrl = Config::Utf8ToWide(result.release.htmlUrl);
                self->m_updateMessage = L"发现新版本 v" + Config::Utf8ToWide(result.release.version);
                auto ignored = Config::IgnoredUpdateVersion();
                self->m_updateBannerVisible = manual || (ignored != result.release.version);
                self->Notify();
            }
            else
            {
                self->m_updateStatus = GProUpdate::Status::UpToDate;
                self->m_latestVersion = result.release.version;
                self->m_updateUrl = Config::Utf8ToWide(GProUpdate::kReleasesPageUrl);
                self->m_updateMessage = L"当前已是最新 USB 测试版";
                self->m_updateBannerVisible = false;
                self->Notify();
            }
        });
    });
}

void AppState::IgnoreAvailableUpdate()
{
    if (!m_latestVersion.empty())
        Config::SetIgnoredUpdateVersion(m_latestVersion);
    m_updateBannerVisible = false;
    Notify();
}

void AppState::InstallUpdate()
{
    if (m_updateCheckInFlight || m_updateStatus != GProUpdate::Status::Available || !m_preview.valid) return;
    m_updateCheckInFlight = true;
    m_updateStatus = GProUpdate::Status::Downloading;
    m_updateBannerVisible = false;
    m_updateMessage = L"正在下载并校验安装包，请稍候…";
    Notify();
    auto self = shared_from_this();
    UpdateChecker::DownloadAsync(m_preview, [self](std::wstring error) {
        self->Post([self, error = std::move(error)] {
            self->m_updateCheckInFlight = false;
            if (error.empty()) { PostQuitMessage(0); return; }
            self->m_updateStatus = GProUpdate::Status::Available;
            self->m_updateMessage = error;
            self->Notify();
            MessageBoxW(nullptr,error.c_str(),L"GProControl 更新",MB_OK | MB_ICONWARNING);
        });
    });
}
