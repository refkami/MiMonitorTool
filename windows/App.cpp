#include "pch.h"
#include "App.h"
#include "Log.h"
#include "TrayIcon.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Dispatching;
using namespace winrt::Microsoft::UI::Xaml;
using namespace TrayProtocol;

App::App(HWND tray) : m_tray(tray)
{
    UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& args) {
        try
        {
            wchar_t code[16]{};
            swprintf_s(code, L"%08X", static_cast<uint32_t>(static_cast<int32_t>(args.Exception())));
            Log::Line(std::wstring(L"UnhandledException hr=0x") + code);
            args.Handled(true);
        }
        catch (...) {}
    });
}

winrt::Microsoft::UI::Xaml::Markup::IXamlType App::GetXamlType(winrt::Windows::UI::Xaml::Interop::TypeName const& type)
{
    return m_metadataProvider.GetXamlType(type);
}

winrt::Microsoft::UI::Xaml::Markup::IXamlType App::GetXamlType(winrt::hstring const& name)
{
    return m_metadataProvider.GetXamlType(name);
}

winrt::com_array<winrt::Microsoft::UI::Xaml::Markup::XmlnsDefinition> App::GetXmlnsDefinitions()
{
    return m_metadataProvider.GetXmlnsDefinitions();
}

void App::OnLaunched(LaunchActivatedEventArgs const&)
{
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"GProControlUiMessages";
    wc.lpfnWndProc = &App::MessageProc;
    if (!RegisterClassW(&wc)) throw_last_error();
    m_endpoint = CreateWindowExW(0, wc.lpszClassName, nullptr, 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!m_endpoint) throw_last_error();
    SetWindowLongPtrW(m_endpoint, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    Resources().MergedDictionaries().Append(Controls::XamlControlsResources());

    m_lifetime = DispatcherQueue::GetForCurrentThread().CreateTimer();
    m_lifetime.Interval(std::chrono::milliseconds(500));
    m_lifetime.Tick([this](auto const&, auto const&) { CheckLifetime(); });
    if (!Request(Ready))
    {
        TerminateProcess(GetCurrentProcess(), ERROR_CANCELLED);
        return;
    }
    m_lifetime.Start();
}

LRESULT App::Request(UINT message, LPARAM value)
{
    DWORD_PTR result{};
    if (!SendMessageTimeoutW(m_tray, message, reinterpret_cast<WPARAM>(m_endpoint), value,
        SMTO_ABORTIFHUNG, 1000, &result)) return 0;
    return static_cast<LRESULT>(result);
}

bool App::SendCopyData(ULONG_PTR id, void const* ptr, size_t size)
{
    COPYDATASTRUCT cds{ id, static_cast<DWORD>(size), const_cast<void*>(ptr) };
    DWORD_PTR result{};
    return SendMessageTimeoutW(m_tray, WM_COPYDATA, reinterpret_cast<WPARAM>(m_endpoint),
        reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG, 1000, &result) && result;
}

LRESULT CALLBACK App::MessageProc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    auto self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, w, l);

    if (message == WM_COPYDATA)
    {
        auto data = reinterpret_cast<COPYDATASTRUCT const*>(l);
        if (reinterpret_cast<HWND>(w) != self->m_tray || !data || !data->lpData) return FALSE;
        if (data->dwData == SnapshotId && data->cbData == sizeof(Snapshot))
        {
            memcpy(&self->m_state, data->lpData, sizeof(Snapshot));
            if (!self->m_updateQueued) self->m_updateQueued = PostMessageW(hwnd, StateChanged, 0, 0) != FALSE;
            return TRUE;
        }
        if (data->dwData == PresetsJsonId)
        {
            self->m_presetsJson.assign(reinterpret_cast<char const*>(data->lpData), data->cbData);
            if (!self->m_updateQueued) self->m_updateQueued = PostMessageW(hwnd, StateChanged, 0, 0) != FALSE;
            return TRUE;
        }
        if (data->dwData == ScanResultsJsonId)
        {
            self->m_scanResultsJson.assign(reinterpret_cast<char const*>(data->lpData), data->cbData);
            if (!self->m_updateQueued) self->m_updateQueued = PostMessageW(hwnd, StateChanged, 0, 0) != FALSE;
            return TRUE;
        }
        return FALSE;
    }

    try
    {
        if (message == Present)
        {
            self->m_serial = static_cast<UINT_PTR>(l);
            self->m_hiddenSince = 0;
            self->Show(static_cast<View>(w));
            return 0;
        }
        if (message == StateChanged)
        {
            self->m_updateQueued = false;
            if (self->m_panel && self->m_panel->IsVisible())
                self->m_panel->ApplyState(self->m_presetsJson);
            if (self->m_settings && self->m_settings->IsVisible())
                self->m_settings->ApplyState(self->m_state, self->m_presetsJson, self->m_scanResultsJson);
            if (self->m_remote && self->m_remote->IsVisible())
                self->m_remote->UpdateTitle(self->m_state.monitorName);
            if (self->m_hud && self->m_hud->IsVisible() && self->m_state.hudIsVolume)
                self->m_hud->UpdateVolume(self->m_state.monitor.volume, self->m_state.monitor.volumeMax, self->m_state.monitor.muted, self->m_state.hudTitle);
            return 0;
        }
    }
    catch (hresult_error const& error) { Log::Line(L"WinUI window error: " + std::wstring(error.message())); }
    return DefWindowProcW(hwnd, message, w, l);
}

void App::Show(View view)
{
    auto sendCmd = [this](Command cmd, int value) {
        PostMessageW(m_tray, UINT(cmd), reinterpret_cast<WPARAM>(m_endpoint), value);
    };
    auto sendParam = [this](std::string const& key, int value) {
        SetParamPayload payload{};
        strncpy_s(payload.key, key.c_str(), _TRUNCATE);
        payload.value = value;
        SendCopyData(SetParamPayloadId, &payload, sizeof(payload));
    };

    switch (view)
    {
    case View::Panel:
    case View::TogglePanel:
        if (!m_panel)
        {
            m_panel = std::make_unique<MainWindow>(m_state, sendCmd, sendParam);
            m_panel->SetTrayRectProvider([this](RECT& rect) { return TrayIcon::GetIconRect(m_tray, rect); });
            m_panel->OnApplyPreset = [this](std::string const& id) {
                SendCopyData(ApplyPresetId, id.data(), id.size());
            };
            m_panel->OnCapturePreset = [this](std::string const& name) {
                SendCopyData(CapturePresetId, name.data(), name.size());
            };
            m_panel->OnSetColorGains = [this](int r, int g, int b) {
                ColorGainsPayload p{ r, g, b };
                SendCopyData(SetColorGainsId, &p, sizeof(p));
            };
            m_panel->OnSetScreenLight = [this](int m, int br, int ct, int cv) {
                ScreenLightPayload p{ m, br, ct, cv };
                SendCopyData(SetScreenLightId, &p, sizeof(p));
            };
            m_panel->OnSetBackLight = [this](int m, int c) {
                BackLightPayload p{ m, c };
                SendCopyData(SetBackLightId, &p, sizeof(p));
            };
            m_panel->OnSendKey = [this](std::string const& key) {
                SendCopyData(SendKeyId, key.data(), key.size());
            };
            m_panel->OnOpenSettings = [this](bool presetsTab) {
                Show(presetsTab ? View::SettingsPresets : View::Settings);
            };
            m_panel->OnOpenRemote = [this] { Show(View::Remote); };
            m_panel->OnExit = [this] { Request(UINT(Command::Exit)); };
        }
        m_panel->ApplyState(m_presetsJson);
        if (view == View::Panel) m_panel->ShowPanel();
        else m_panel->TogglePanel();
        break;

    case View::Settings:
    case View::SettingsPresets:
        if (!m_settings)
        {
            m_settings = std::make_unique<SettingsWindow>();
            m_settings->OnCaptureChanged = [this](int mode) { return Request(UINT(Command::SetCapture), mode) != 0; };
            m_settings->OnSaved = [this] { Request(UINT(Command::DeviceChanged)); };
            m_settings->OnReloadSettings = [this] { Request(UINT(Command::ReloadSettings)); };
            m_settings->OnStartLanScan = [this] { Request(UINT(Command::StartLanScan)); };
            m_settings->OnStartLanDiscovery = [this] { Request(UINT(Command::StartLanDiscovery)); };
            m_settings->OnInstallCompanion = [this](std::string const& adbAddrUtf8) {
                SendCopyData(InstallCompanionId, adbAddrUtf8.data(), adbAddrUtf8.size());
            };
            m_settings->OnApplyPreset = [this](std::string const& id) {
                SendCopyData(ApplyPresetId, id.data(), id.size());
            };
            m_settings->OnSavePresetsJson = [this](std::string const& json) {
                SendCopyData(SavePresetsJsonId, json.data(), json.size());
            };
            m_settings->OnCapturePreset = [this](std::string const& name) {
                SendCopyData(CapturePresetId, name.data(), name.size());
            };
            m_settings->OnUpdatePresetSlot = [this](std::string const& id) {
                SendCopyData(UpdatePresetSlotId, id.data(), id.size());
            };
            m_settings->OnInstallUpdate = [this] { Request(UINT(Command::InstallUpdate), 0); };
            m_settings->OnCheckForUpdates = [this] { Request(UINT(Command::CheckForUpdates), 1); };
        }
        m_settings->ApplyState(m_state, m_presetsJson, m_scanResultsJson);
        m_settings->Show(view == View::SettingsPresets ? 1 : 0);
        break;

    case View::Remote:
        if (!m_remote)
        {
            m_remote = std::make_unique<RemoteWindow>();
            m_remote->OnSendKey = [this](std::string const& key) {
                SendCopyData(SendKeyId, key.data(), key.size());
            };
        }
        m_remote->Show(m_state.monitorName);
        break;

    case View::Hud:
    case View::PreviewHud:
        if (!m_hud) m_hud = std::make_unique<OverlayHud>();
        if (view == View::PreviewHud)
            m_hud->ShowAction(L"预设组 · FPS 竞技", L"HDR 槽位 · 共 12 项参数");
        else if (m_state.hudIsVolume)
            m_hud->ShowVolume(m_state.monitor.volume, m_state.monitor.volumeMax, m_state.monitor.muted, m_state.hudTitle);
        else
            m_hud->ShowAction(m_state.hudTitle, m_state.hudSubtitle);
        break;
    }
}

void App::CheckLifetime()
{
    if (!m_serial || (m_panel && m_panel->IsVisible()) || (m_settings && m_settings->IsVisible()) ||
        (m_remote && m_remote->IsVisible()) || (m_hud && m_hud->IsVisible()))
    {
        m_hiddenSince = 0;
        return;
    }
    auto now = GetTickCount64();
    if (!m_hiddenSince) m_hiddenSince = now;
    if (now - m_hiddenSince >= 1500)
        PostMessageW(m_tray, Retire, reinterpret_cast<WPARAM>(m_endpoint), static_cast<LPARAM>(m_serial));
}
