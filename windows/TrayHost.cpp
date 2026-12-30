#include "pch.h"

#include "Adb.h"
#include "AppState.h"
#include "Config.h"
#include "Hotkeys.h"
#include "Log.h"
#include "TrayIcon.h"
#include "Microphone.h"
#include "TrayProtocol.h"
#include "VolumeKeys.h"

#include <commctrl.h>

namespace
{
    using namespace TrayProtocol;
    constexpr UINT RunCallbacks = WM_APP + 140;
    constexpr UINT PublishState = WM_APP + 141;
    constexpr UINT_PTR PollTimer         = 1;
    constexpr UINT_PTR FirstRunTimer     = 2;
    constexpr UINT_PTR PublishRetryTimer = 3;
    constexpr UINT_PTR UiExitTimer       = 4;
    constexpr UINT_PTR BluetoothTimer    = 5;
    constexpr UINT_PTR HdrPollTimer      = 6;
    constexpr UINT_PTR UpdateCheckTimer  = 7;
    constexpr UINT_PTR DisplayChangeTimer = 8;
    constexpr ULONGLONG UiStartupTimeoutMs = 15000;

    struct CallbackQueue
    {
        std::mutex lock;
        HWND window{};
        std::vector<std::function<void()>> pending;

        void Post(std::function<void()> callback)
        {
            std::lock_guard guard(lock);
            if (!window) return;
            if (pending.empty() && !PostMessageW(window, RunCallbacks, 0, 0)) return;
            pending.push_back(std::move(callback));
        }

        void Drain()
        {
            std::vector<std::function<void()>> batch;
            {
                std::lock_guard guard(lock);
                pending.swap(batch);
            }
            for (auto& callback : batch) callback();
        }

        void Close()
        {
            std::lock_guard guard(lock);
            window = nullptr;
            pending.clear();
        }
    };

    class TrayHost
    {
    public:
        int Run()
        {
            if (!tray.Install(
                [this] { Show(View::TogglePanel); },
                [this](int command) {
                    switch (command)
                    {
                    case 1: Show(View::Panel); break;
                    case 2: state->RefreshFull(); break;
                    case 3: Show(View::Settings); break;
                    case 5: Show(View::SettingsPresets); break;
                    case 6: Show(View::Remote); break;
                    case 7: MonitorMic::Disable(); Changed(); break;
                    case 8:
                        if (!MonitorMic::Enable(Config::LanAddress().value_or(L""), L"")) Show(View::Settings);
                        Changed();
                        break;
                    case 4: PostQuitMessage(0); break;
                    }
                },
                [this](std::string const& presetId) {
                    state->ApplyPresetById(presetId, true);
                }))
            {
                return 1;
            }

            if (!SetWindowSubclass(tray.Window(), WindowProc, 1, reinterpret_cast<DWORD_PTR>(this)))
                return 1;

            callbacks->window = tray.Window();
            hotkeys.SetWindow(tray.Window());
            state = std::make_shared<AppState>([queue = callbacks](auto cb) { queue->Post(std::move(cb)); });
            state->AddChangeHandler([this] { Changed(); });
            state->OnPresetsChanged = [this] { SyncPresetsToSystem(); };
            state->OnHudRequested = [this] { Show(View::Hud); };
            state->OnBluetoothDeadlineChanged = [this] { ArmBluetoothTimer(); };

            SyncPresetsToSystem();

            auto initialMode = static_cast<VolumeKeyMode>(Config::VolumeKeyCaptureMode());
            if (initialMode != VolumeKeyMode::Off && !SetCaptureMode(initialMode))
                Log::Line(L"Volume key listener could not start");

            SetTimer(tray.Window(), PollTimer, 10000, nullptr);
            SetTimer(tray.Window(), HdrPollTimer, 3000, nullptr);
            if (Config::AutoCheckUpdates())
                SetTimer(tray.Window(), UpdateCheckTimer, 6000, nullptr);
            if (!Config::DeviceAddress() && !Config::HasSavedMode())
                SetTimer(tray.Window(), FirstRunTimer, 800, nullptr);

            state->DeviceChanged();
            Log::Line(L"GProControl tray host installed");

            if (PreviewEnabled(L"GPRO_NO_AUTO_HIDE")) Show(View::Panel);
            if (PreviewEnabled(L"GPRO_PREVIEW_SETTINGS")) Show(View::Settings);

            MonitorMic::Receiver microphone;
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0)
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }

            hotkeys.UnregisterAll();
            keys.Stop();
            state->StopBluetooth();
            callbacks->Close();
            if (child)
            {
                TerminateProcess(child.get(), 0);
                WaitForSingleObject(child.get(), 1000);
            }
            RemoveWindowSubclass(tray.Window(), WindowProc, 1);
            return 0;
        }

    private:
        static bool PreviewEnabled(wchar_t const* name, wchar_t expected = L'1')
        {
            wchar_t value[8]{};
            return GetEnvironmentVariableW(name, value, 8) == 1 && value[0] == expected;
        }

        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
        {
            auto& host = *reinterpret_cast<TrayHost*>(data);
            if (msg == RunCallbacks) { host.callbacks->Drain(); return 0; }
            if (msg == WM_CLOSE || (msg == WM_ENDSESSION && w)) { PostQuitMessage(0); return 0; }
            if (msg == WM_DISPLAYCHANGE)
            {
                // Coalesce resolution/refresh/colour changes from one EDID transition.
                if (!SetTimer(hwnd, DisplayChangeTimer, 180, nullptr)) host.state->PollWindowsHdr();
                return 0;
            }
            if (msg == WM_POWERBROADCAST && w == PBT_APMSUSPEND)
            {
                MonitorMic::PowerChanged(true);
                return TRUE;
            }
            if (msg == WM_POWERBROADCAST && w == PBT_APMRESUMEAUTOMATIC)
            {
                MonitorMic::PowerChanged(false);
                Log::Line(L"Windows resumed from sleep, refreshing connection");
                host.state->Refresh();
                return TRUE;
            }
            if (msg == WM_HOTKEY)
            {
                auto action = host.hotkeys.ResolveAction(static_cast<int>(w));
                if (action == "__cycle__") host.state->CyclePreset();
                else if (!action.empty()) host.state->ApplyPresetById(action, true);
                return 0;
            }
            if (msg == WM_COPYDATA)
            {
                return host.HandleCopyData(reinterpret_cast<HWND>(w), reinterpret_cast<COPYDATASTRUCT const*>(l));
            }
            if (msg == PublishState)
            {
                host.publishQueued = false;
                if (!host.endpoint) return 0;
                if (!host.SendSnapshot())
                {
                    SetTimer(hwnd, PublishRetryTimer, 500, nullptr);
                    return 0;
                }
                size_t sent = 0;
                while (sent < host.pendingViews.size() && host.Deliver(host.pendingViews[sent])) ++sent;
                host.pendingViews.erase(host.pendingViews.begin(), host.pendingViews.begin() + sent);
                if (!host.pendingViews.empty()) SetTimer(hwnd, PublishRetryTimer, 500, nullptr);
                return 0;
            }
            if (msg == WM_TIMER)
            {
                switch (w)
                {
                case UiExitTimer: host.CollectUi(); return 0;
                case PollTimer:
                    host.CollectUi();
                    if (host.child && !host.endpoint && !host.retiring &&
                        GetTickCount64() - host.uiStartedAt >= UiStartupTimeoutMs)
                    {
                        Log::Line(L"WinUI process did not signal readiness");
                        host.pendingViews.clear();
                        host.StopUi(ERROR_TIMEOUT);
                    }
                    host.state->Refresh(true);
                    return 0;
                case DisplayChangeTimer:
                    KillTimer(hwnd, DisplayChangeTimer);
                    host.state->PollWindowsHdr();
                    return 0;
                case HdrPollTimer:
                    host.state->PollWindowsHdr();
                    return 0;
                case BluetoothTimer:
                    KillTimer(hwnd, BluetoothTimer);
                    host.state->TickBluetooth();
                    return 0;
                case FirstRunTimer:
                    KillTimer(hwnd, FirstRunTimer);
                    if (!Config::DeviceAddress() && !Config::HasSavedMode()) host.Show(View::Settings);
                    return 0;
                case PublishRetryTimer:
                    KillTimer(hwnd, PublishRetryTimer);
                    host.QueuePublish();
                    return 0;
                case UpdateCheckTimer:
                    KillTimer(hwnd, UpdateCheckTimer);
                    if (Config::AutoCheckUpdates()) host.state->CheckForUpdates(false);
                    return 0;
                }
            }
            HWND sender = reinterpret_cast<HWND>(w);
            if (msg == Ready)
            {
                DWORD pid{};
                GetWindowThreadProcessId(sender, &pid);
                if (!host.child || host.retiring || pid != GetProcessId(host.child.get()) || host.endpoint) return 0;
                host.endpoint = sender;
                host.lastSentPresetsJson.clear();
                host.lastSentScanJson.clear();
                host.QueuePublish();
                return 1;
            }
            if (msg == Retire)
            {
                if (!sender || sender != host.endpoint || !host.pendingViews.empty() ||
                    static_cast<UINT_PTR>(l) != host.serial) return 0;
                return host.StopUi(0);
            }
            if (msg >= UINT(Command::Refresh) && msg <= UINT(Command::Exit))
                return sender && sender == host.endpoint ? host.CommandFromUi(Command(msg), static_cast<int>(l)) : 0;
            return DefSubclassProc(hwnd, msg, w, l);
        }

        LRESULT HandleCopyData(HWND sender, COPYDATASTRUCT const* cds)
        {
            if (!sender || sender != endpoint || !cds || !cds->lpData) return FALSE;
            switch (cds->dwData)
            {
            case SetParamPayloadId:
                if (cds->cbData == sizeof(SetParamPayload))
                {
                    auto const* p = reinterpret_cast<SetParamPayload const*>(cds->lpData);
                    std::string key(p->key, strnlen(p->key, sizeof(p->key)));
                    state->SetParam(key, p->value);
                    return TRUE;
                }
                return FALSE;
            case SetColorGainsId:
                if (cds->cbData == sizeof(ColorGainsPayload))
                {
                    auto const* p = reinterpret_cast<ColorGainsPayload const*>(cds->lpData);
                    state->SetColorGains(p->r, p->g, p->b);
                    return TRUE;
                }
                return FALSE;
            case SetScreenLightId:
                if (cds->cbData == sizeof(ScreenLightPayload))
                {
                    auto const* p = reinterpret_cast<ScreenLightPayload const*>(cds->lpData);
                    state->SetScreenLight(p->mode, p->brightness, p->colorTemp, p->colorValue);
                    return TRUE;
                }
                return FALSE;
            case SetBackLightId:
                if (cds->cbData == sizeof(BackLightPayload))
                {
                    auto const* p = reinterpret_cast<BackLightPayload const*>(cds->lpData);
                    state->SetBackLight(p->mode, p->color);
                    return TRUE;
                }
                return FALSE;
            case SendKeyId:
            {
                std::string key(reinterpret_cast<char const*>(cds->lpData), cds->cbData);
                state->SendRemoteKey(key);
                return TRUE;
            }
            case ApplyPresetId:
            {
                std::string id(reinterpret_cast<char const*>(cds->lpData), cds->cbData);
                state->ApplyPresetById(id, true);
                return TRUE;
            }
            case SavePresetsJsonId:
            {
                std::string json(reinterpret_cast<char const*>(cds->lpData), cds->cbData);
                state->ReplacePresetsFromJson(json);
                return TRUE;
            }
            case CapturePresetId:
            {
                std::string name(reinterpret_cast<char const*>(cds->lpData), cds->cbData);
                state->CaptureNewPreset(name);
                return TRUE;
            }
            case UpdatePresetSlotId:
            {
                std::string id(reinterpret_cast<char const*>(cds->lpData), cds->cbData);
                state->UpdatePresetSlot(id);
                return TRUE;
            }
            case InstallCompanionId:
            {
                std::string addrUtf8(reinterpret_cast<char const*>(cds->lpData), cds->cbData);
                state->InstallCompanionApp(Config::Utf8ToWide(addrUtf8));
                return TRUE;
            }
            default:
                return FALSE;
            }
        }

        LRESULT CommandFromUi(Command command, int value)
        {
            switch (command)
            {
            case Command::Refresh: state->Refresh(); break;
            case Command::RefreshFull: state->RefreshFull(); break;
            case Command::SwitchSource: state->SwitchSource(value); break;
            case Command::BeginVolumeDrag: state->BeginVolumeDrag(); break;
            case Command::SetVolume: state->SetVolume(value); break;
            case Command::BeginBacklightDrag: state->BeginBacklightDrag(); break;
            case Command::SetBacklight: state->SetBacklight(value); break;
            case Command::ToggleMute: state->ToggleMute(); break;
            case Command::ResetPictureMode: state->ResetPictureMode(); break;
            case Command::DeviceChanged: state->DeviceChanged(); break;
            case Command::SetCapture: return SetCaptureMode(static_cast<VolumeKeyMode>(std::clamp(value, 0, 2)));
            case Command::StartLanScan: state->StartLanScan(); break;
            case Command::StartLanDiscovery: state->StartLanDiscovery(); break;
            case Command::CyclePreset: state->CyclePreset(); break;
            case Command::RestoreBaseline: state->RestoreBaseline(); break;
            case Command::ReloadSettings: state->ReloadSettings(); break;
            case Command::CheckForUpdates: state->CheckForUpdates(value != 0); break;
            case Command::InstallUpdate: state->InstallUpdate(); break;
            case Command::IgnoreUpdate: state->IgnoreAvailableUpdate(); break;
            case Command::Exit: PostQuitMessage(0); break;
            }
            return 1;
        }

        void SyncPresetsToSystem(bool syncHotkeys = true)
        {
            if (syncHotkeys)
                hotkeys.SyncFromPresets(state->Presets());
            auto const& activeId = state->ActivePresetId();
            if (!syncHotkeys && activeId == lastMenuActivePresetId)
                return;
            lastMenuActivePresetId = activeId;
            std::vector<TrayPresetMenuEntry> entries;
            for (auto const& p : state->Presets())
            {
                entries.push_back({ p.id, Config::Utf8ToWide(p.name), p.id == activeId });
            }
            tray.SetPresetMenuEntries(std::move(entries));
        }

        bool SetCaptureMode(VolumeKeyMode mode)
        {
            bool enabled = (mode != VolumeKeyMode::Off);
            if (enabled && !keys.Start([this, queue = callbacks](VolumeKeyAction action) {
                queue->Post([this, action] { if (captureMode != VolumeKeyMode::Off) state->HandleVolumeKey(action); });
            })) return false;
            captureMode = mode;
            keys.SetMode(mode);
            keys.SetCapture(enabled && state->CanCaptureVolumeKeys());
            if (!enabled)
            {
                keys.Stop();
                state->ResetVolumeAcceleration();
            }
            return true;
        }

        void Changed()
        {
            keys.SetCapture(captureMode != VolumeKeyMode::Off && state->CanCaptureVolumeKeys());
            SyncPresetsToSystem(false);
            TrayVisualState visual = TrayVisualState::NotConfigured;
            auto snap = state->Snapshot();
            std::wstring prefix = snap.monitorName[0] ? std::wstring(snap.monitorName) : L"小米显示器";
            std::wstring tooltip = prefix + L" · 未配置设备";
            if (snap.lan)
            {
                if (!snap.configured)
                {
                    visual = TrayVisualState::NotConfigured;
                    tooltip = prefix + L" · 局域网未配置";
                }
                else
                {
                    visual = snap.online ? TrayVisualState::Online : TrayVisualState::Offline;
                    tooltip = prefix + L" · " + Ble::Detail(snap.bleStatus, snap.bleError, snap.bleCommand, true);
                    if (snap.online) tooltip += L" · " + state->CurrentSourceName();
                }
            }
            else if (snap.bluetooth)
            {
                visual = snap.online ? TrayVisualState::Online : TrayVisualState::Offline;
                tooltip = prefix + L" · " + Ble::Detail(snap.bleStatus, snap.bleError, snap.bleCommand, false);
                if (snap.online) tooltip += L" · " + state->CurrentSourceName();
            }
            else if (snap.adbMissing)
            {
                visual = TrayVisualState::AdbMissing;
                tooltip = prefix + L" · 未找到 adb";
            }
            else if (snap.configured)
            {
                visual = snap.online ? TrayVisualState::Online : TrayVisualState::Offline;
                tooltip = prefix + (snap.online ? L" · ADB 已连接 " : L" · ADB 未连接 ");
                tooltip += Config::DeviceAddress().value_or(L"");
                if (snap.online) tooltip += L" · " + state->CurrentSourceName();
            }
            if (MonitorMic::Enabled()) tooltip += L" · " + MonitorMic::Status();
            tray.SetVisualState(visual, tooltip);
            QueuePublish();
        }

        void ArmBluetoothTimer()
        {
            auto due = state->BluetoothDeadline();
            if (due == Ble::Client::Clock::time_point::max()) KillTimer(tray.Window(), BluetoothTimer);
            else
            {
                auto delay = std::chrono::ceil<std::chrono::milliseconds>(due - Ble::Client::Clock::now()).count();
                SetTimer(tray.Window(), BluetoothTimer, static_cast<UINT>(std::max<int64_t>(1, delay)), nullptr);
            }
        }

        void QueuePublish()
        {
            if (endpoint && !publishQueued)
                publishQueued = PostMessageW(tray.Window(), PublishState, 0, 0) != FALSE;
        }

        bool SendCopyData(ULONG_PTR id, void const* ptr, size_t size)
        {
            COPYDATASTRUCT data{ id, static_cast<DWORD>(size), const_cast<void*>(ptr) };
            DWORD_PTR result{};
            return SendMessageTimeoutW(endpoint, WM_COPYDATA, reinterpret_cast<WPARAM>(tray.Window()),
                reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 200, &result) && result;
        }

        bool SendSnapshot()
        {
            auto snap = state->Snapshot();
            if (!SendCopyData(SnapshotId, &snap, sizeof(snap))) return false;
            auto const& presetsJson = state->PresetsJson();
            if (!presetsJson.empty() && presetsJson != lastSentPresetsJson)
            {
                // WM_COPYDATA can re-enter the tray. Keep a stable copy only on changes.
                auto sending = presetsJson;
                if (SendCopyData(PresetsJsonId, sending.data(), sending.size()))
                    lastSentPresetsJson = std::move(sending);
            }
            auto scanJson = state->LastScanResultsJson();
            if (!scanJson.empty() && scanJson != lastSentScanJson)
            {
                if (SendCopyData(ScanResultsJsonId, scanJson.data(), scanJson.size()))
                    lastSentScanJson = std::move(scanJson);
            }
            return true;
        }

        bool StopUi(DWORD exitCode)
        {
            if (!TerminateProcess(child.get(), exitCode) && WaitForSingleObject(child.get(), 0) != WAIT_OBJECT_0)
                return false;
            retiring = true;
            endpoint = nullptr;
            KillTimer(tray.Window(), PublishRetryTimer);
            SetTimer(tray.Window(), UiExitTimer, 50, nullptr);
            return true;
        }

        void CollectUi()
        {
            if (!child || WaitForSingleObject(child.get(), 0) != WAIT_OBJECT_0) return;
            child.close();
            endpoint = nullptr;
            KillTimer(tray.Window(), PublishRetryTimer);
            KillTimer(tray.Window(), UiExitTimer);
            state->CancelDrags();
            if (!retiring) pendingViews.clear();
            retiring = false;
            if (!pendingViews.empty() && !StartUi()) pendingViews.clear();
        }

        bool Deliver(View view)
        {
            if (view != View::Hud && view != View::PreviewHud)
                AllowSetForegroundWindow(GetProcessId(child.get()));
            if (!PostMessageW(endpoint, Present, static_cast<WPARAM>(view), serial + 1)) return false;
            ++serial;
            return true;
        }

        bool StartUi()
        {
            wchar_t path[32768]{};
            auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
            if (!length || length >= std::size(path)) return false;
            std::wstring args = L"\"" + std::wstring(path, length) + L"\" --ui " + std::to_wstring(GetCurrentProcessId());
            STARTUPINFOW startup{ sizeof(startup) };
            PROCESS_INFORMATION info{};
            if (!CreateProcessW(path, args.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info))
            {
                Log::Line(L"Unable to start WinUI process: " + std::to_wstring(GetLastError()));
                return false;
            }
            CloseHandle(info.hThread);
            child.attach(info.hProcess);
            uiStartedAt = GetTickCount64();
            return true;
        }

        void Show(View view)
        {
            CollectUi();
            if (!child && !StartUi()) return;
            if (view != View::Hud || pendingViews.empty() || pendingViews.back() != view)
                pendingViews.push_back(view);
            QueuePublish();
        }

        TrayIcon tray;
        HotkeyManager hotkeys;
        std::shared_ptr<CallbackQueue> callbacks = std::make_shared<CallbackQueue>();
        std::shared_ptr<AppState> state;
        VolumeKeys keys;
        VolumeKeyMode captureMode{ VolumeKeyMode::Off };
        winrt::handle child;
        HWND endpoint{};
        UINT_PTR serial{};
        ULONGLONG uiStartedAt{};
        bool publishQueued{};
        bool retiring{};
        std::vector<View> pendingViews;
        std::string lastMenuActivePresetId;
        std::string lastSentPresetsJson;
        std::string lastSentScanJson;
    };
}

int RunTray()
{
    HANDLE instance = CreateMutexW(nullptr, FALSE, L"Local\\GProControl.Tray.SingleInstance");
    if (!instance) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND window{};
        for (int i = 0; !window && i < 50; ++i)
        {
            window = FindWindowW(kTrayWindowClass, nullptr);
            if (!window) Sleep(20);
        }
        if (window)
        {
            DWORD pid{};
            GetWindowThreadProcessId(window, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(window, kTrayShowPanelMessage, 0, 0);
        }
        CloseHandle(instance);
        return window ? 0 : 1;
    }
    int result = TrayHost().Run();
    CloseHandle(instance);
    return result;
}
