#include "pch.h"
#include "SettingsWindow.h"
#include "Microphone.h"
#include <chrono>

#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <limits>
#include <microsoft.ui.xaml.window.h>

#include "Config.h"
#include "Log.h"
#include "Startup.h"
#include "UiTheme.h"
#include "UpdateCore.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Windowing;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Controls::Primitives;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Microsoft::UI::Xaml::Media;

namespace
{
    void RunDiagnostic(Button button, TextBox report, bool online)
    {
        button.IsEnabled(false);
        report.Visibility(Visibility::Visible);
        report.Text(L"正在检查本机状态…");
        auto queue=button.DispatcherQueue();
        auto deliver=[weakButton=winrt::make_weak(button),weakBox=winrt::make_weak(report)](std::wstring const& text) {
            if(auto btn=weakButton.get()) btn.IsEnabled(true);
            if(auto box=weakBox.get()){
                box.Text(hstring(text));
                box.SelectAll();
            }
        };
        try {
            std::thread([queue,deliver,online] {
                std::wstring message;
                auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
                try {
                    message=L"GProControl "+Config::Utf8ToWide(GPRO_APP_VERSION)+L" · Windows x64\r\n"+
                        MonitorMic::Diagnostic(online);
                } catch (...) { message=L"D10 未能读取本机状态，请重试。"; }
                if(SUCCEEDED(hr))CoUninitialize();
                try {
                    queue.TryEnqueue([deliver,message=std::move(message)]{deliver(message);});
                } catch (...) { /* Settings process is shutting down. */ }
            }).detach();
        } catch (...) { deliver(L"D10 无法启动诊断，请重试。"); }
    }

    constexpr uint32_t kModChoices[] = {
        0,
        GPro::kModControl | GPro::kModAlt,
        GPro::kModControl | GPro::kModShift,
        GPro::kModAlt | GPro::kModShift,
        GPro::kModWin | GPro::kModShift,
    };

    struct KeyChoice { uint32_t vk; wchar_t const* label; };
    std::vector<KeyChoice> const& KeyChoices()
    {
        static std::vector<KeyChoice> list = [] {
            std::vector<KeyChoice> out;
            out.push_back({ 0, L"无" });
            for (wchar_t c = L'1'; c <= L'9'; ++c) out.push_back({ static_cast<uint32_t>(c), nullptr });
            out.push_back({ static_cast<uint32_t>('0'), L"0" });
            for (uint32_t i = 0; i < 12; ++i) out.push_back({ 0x70 + i, nullptr });
            for (wchar_t c = L'A'; c <= L'Z'; ++c) out.push_back({ static_cast<uint32_t>(c), nullptr });
            return out;
        }();
        return list;
    }

    std::wstring KeyChoiceLabel(uint32_t vk)
    {
        if (vk == 0) return L"无";
        if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z'))
            return std::wstring(1, static_cast<wchar_t>(vk));
        if (vk >= 0x70 && vk <= 0x7B)
            return L"F" + std::to_wstring(vk - 0x70 + 1);
        return L"VK" + std::to_wstring(vk);
    }

    constexpr int kSdrModes[]        = { 14, 10, 9 };
    constexpr int kHdrModes[]        = { 18, 16, 17 };
    constexpr int kColorTemps[]      = { 0, 1, 2, 8, 3 };
    constexpr int kGamuts[]          = { 0, 3, 6, 4, 5, 7 };
    constexpr int kResponses[]       = { 1, 2, 3 };
    constexpr int kMemcValues[]      = { 0, 1, 2, 3 };
    constexpr int kHdrToneValues[]   = { 0, 1, 2, 3 };
    constexpr int kCrosshairValues[] = { 0, 1, 2, 3, 4, 5 };
    constexpr int kSniperValues[]    = { 0, 1, 3, 5, 7, 10 };
    constexpr int kFpsValues[]       = { 0, 1, 2 };
    constexpr int kTimerValues[]     = { 0, 60, 300, 1800, 3600 };
    constexpr int kSoundOutputs[]    = { 0, 8, 5 };
    constexpr int kSources[]         = { 29, 23, 24, 30 };

    template<size_t N>
    int IndexOf(int const (&arr)[N], int value, int fallback = 0)
    {
        for (size_t i = 0; i < N; ++i) if (arr[i] == value) return static_cast<int>(i);
        return fallback;
    }

    void AddCol(Grid const& g, GridUnitType t, double v)
    {
        ColumnDefinition d; d.Width(GridLength{ v, t }); g.ColumnDefinitions().Append(d);
    }
}

SettingsWindow::SettingsWindow()
{
    m_window = Window();
    m_window.SystemBackdrop(DesktopAcrylicBackdrop());
    check_hresult(m_window.as<IWindowNative>()->get_WindowHandle(&m_hwnd));
    m_appWindow = m_window.AppWindow();
    m_appWindow.Title(L"设置与预设管理 · GProControl");
    if (auto presenter = m_appWindow.Presenter().try_as<OverlappedPresenter>())
    {
        presenter.IsResizable(false);
        presenter.IsMaximizable(false);
        presenter.IsMinimizable(false);
    }
    SetWindowSubclass(m_hwnd, &SettingsWindow::FrameSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    m_appWindow.Closing([this](auto const&, AppWindowClosingEventArgs const& args) {
        args.Cancel(true);
        Hide();
    });
    BuildUi();
    ApplyTheme();
    SelectTab(0);
    m_root.ActualThemeChanged([this](auto const&, auto const&) { ApplyTheme(); });
    m_root.Loaded([this](auto const&, auto const&) {
        ResizeToContent();
        if (!m_xamlRootHooked)
        {
            if (auto xamlRoot = m_root.XamlRoot())
            {
                m_xamlRootHooked = true;
                m_lastScale = xamlRoot.RasterizationScale();
                xamlRoot.Changed([this](auto const& sender, auto const&) {
                    double scale = sender.RasterizationScale();
                    if (scale > 0.0 && std::abs(scale - m_lastScale) > 0.001)
                    {
                        m_lastScale = scale;
                        ScheduleDisplayRelayout();
                    }
                });
            }
        }
    });
}

SettingsWindow::~SettingsWindow()
{
    if (m_micTimer) m_micTimer.Stop();
    if (m_hwnd)
    {
        RemoveWindowSubclass(m_hwnd, &SettingsWindow::FrameSubclassProc, 1);
        m_hwnd = nullptr;
    }
}

LRESULT CALLBACK SettingsWindow::FrameSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR refData)
{
    if (message == WM_NCDESTROY)
    {
        RemoveWindowSubclass(window, &SettingsWindow::FrameSubclassProc, subclassId);
        return DefSubclassProc(window, message, wParam, lParam);
    }
    LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    if (refData && (message == WM_DISPLAYCHANGE || message == WM_DPICHANGED ||
        (message == WM_SETTINGCHANGE && wParam == SPI_SETWORKAREA)))
    {
        reinterpret_cast<SettingsWindow*>(refData)->ScheduleDisplayRelayout();
    }
    return result;
}

void SettingsWindow::BuildUi()
{
    m_root = Grid();
    m_root.Padding(Thickness{ 24, 20, 24, 20 });

    Grid shell;
    RowDefinition r0, r1;
    r0.Height(GridLength{ 0, GridUnitType::Auto });
    r1.Height(GridLength{ 1, GridUnitType::Star });
    shell.RowDefinitions().Append(r0);
    shell.RowDefinitions().Append(r1);
    shell.RowSpacing(16);

    StackPanel topBar;
    topBar.Spacing(12);
    TextBlock heading;
    heading.Text(L"GProControl 设置");
    heading.FontSize(22);
    heading.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
    topBar.Children().Append(heading);

    Grid tabBar;
    tabBar.ColumnSpacing(8);
    wchar_t const* titles[] = { L"连接设置", L"预设组管理", L"联动与系统" };
    for (int i = 0; i < 3; ++i)
    {
        AddCol(tabBar, GridUnitType::Star, 1);
        ToggleButton btn;
        btn.Content(box_value(titles[i]));
        btn.HorizontalAlignment(HorizontalAlignment::Stretch);
        btn.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
        btn.Click([this, i](auto const&, auto const&) { SelectTab(i); });
        Grid::SetColumn(btn, i);
        tabBar.Children().Append(btn);
        m_tabButtons.push_back(btn);
    }
    topBar.Children().Append(tabBar);
    shell.Children().Append(topBar);

    ScrollViewer scroll;
    scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
    StackPanel pages;
    m_tabPanels.push_back(BuildConnectionTab());
    m_tabPanels.push_back(BuildPresetsTab());
    m_tabPanels.push_back(BuildSystemTab());
    for (auto const& p : m_tabPanels) pages.Children().Append(p);
    scroll.Content(pages);
    Grid::SetRow(scroll, 1);
    shell.Children().Append(scroll);

    m_root.Children().Append(shell);
    m_root.KeyDown([this](auto const&, KeyRoutedEventArgs const& args) {
        if (args.Key() == winrt::Windows::System::VirtualKey::Escape) { Hide(); args.Handled(true); }
    });
    m_window.Content(m_root);
}

StackPanel SettingsWindow::BuildConnectionTab()
{
    StackPanel tab;
    tab.Spacing(14);
    auto secondaryBrush = Application::Current().Resources().Lookup(box_value(L"TextFillColorSecondaryBrush")).as<Brush>();
    auto cardBg = Application::Current().Resources().Lookup(box_value(L"CardBackgroundFillColorDefaultBrush")).as<Brush>();
    auto cardBorder = Application::Current().Resources().Lookup(box_value(L"CardStrokeColorDefaultBrush")).as<Brush>();

    m_mode = ComboBox();
    m_mode.Header(box_value(L"连接方式"));
    m_mode.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_mode.Items().Append(box_value(L"局域网直连（推荐 · 极速低延迟，无需蓝牙，支持完整控制）"));
    m_mode.Items().Append(box_value(L"蓝牙直连 BLE（离线低功耗，显示器断网也可控）"));
    m_mode.Items().Append(box_value(L"纯 ADB 模式（免装伴侣 App，依赖无线 ADB 调试）"));
    tab.Children().Append(m_mode);

    // LAN Direct section
    m_lanSection = StackPanel();
    m_lanSection.Spacing(8);
    Grid lanRow;
    lanRow.ColumnSpacing(8);
    AddCol(lanRow, GridUnitType::Star, 1);
    AddCol(lanRow, GridUnitType::Auto, 0);

    m_lanAddressField = TextBox();
    m_lanAddressField.Header(box_value(L"显示器局域网地址"));
    m_lanAddressField.PlaceholderText(L"例如 192.168.1.100:27892");
    m_lanAddressField.MaxLength(64);
    m_lanAddressField.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_lanAddressField.TextChanged([this](auto const&, auto const&) { ClearError(); });
    lanRow.Children().Append(m_lanAddressField);

    m_discoverLanBtn = Button();
    m_discoverLanBtn.Content(box_value(L"自动发现"));
    m_discoverLanBtn.VerticalAlignment(VerticalAlignment::Bottom);
    m_discoverLanBtn.Click([this](auto const&, auto const&) { if (OnStartLanDiscovery) OnStartLanDiscovery(); });
    Grid::SetColumn(m_discoverLanBtn, 1);
    lanRow.Children().Append(m_discoverLanBtn);
    m_lanSection.Children().Append(lanRow);

    m_lanScanResultsPanel = StackPanel();
    m_lanScanResultsPanel.Spacing(4);
    m_lanSection.Children().Append(m_lanScanResultsPanel);

    TextBlock lanHint;
    lanHint.Text(L"电脑与显示器处于同一局域网时，直接连接伴侣 App（默认端口 27892），响应最快且无需电脑蓝牙。");
    lanHint.FontSize(12); lanHint.TextWrapping(TextWrapping::Wrap); lanHint.Foreground(secondaryBrush);
    m_lanSection.Children().Append(lanHint);
    tab.Children().Append(m_lanSection);

    // BLE hint section (shown only in BLE mode)
    m_bleSection = StackPanel();
    m_bleSection.Spacing(8);
    TextBlock bleHint;
    bleHint.Text(L"显示器安装并开启伴侣 App 的蓝牙服务后，即使关闭显示器 Wi-Fi 也能通过低功耗蓝牙控制全部画质/游戏/灯效与预设。");
    bleHint.FontSize(12); bleHint.TextWrapping(TextWrapping::Wrap); bleHint.Foreground(secondaryBrush);
    m_bleSection.Children().Append(bleHint);
    tab.Children().Append(m_bleSection);

    // Shared Companion Token + Status (shown in both LAN and BLE modes)
    m_companionTokenSection = StackPanel();
    m_companionTokenSection.Spacing(8);
    m_tokenField = PasswordBox();
    m_tokenField.Header(box_value(L"伴侣 App 配对 Token"));
    m_tokenField.PlaceholderText(L"可在显示器端伴侣 App 首页查看，或通过下方一键安装自动同步");
    m_tokenField.MaxLength(113);
    m_tokenField.PasswordChanged([this](auto const&, auto const&) { ClearError(); });
    m_companionTokenSection.Children().Append(m_tokenField);

    Grid statusRow;
    statusRow.ColumnSpacing(10);
    AddCol(statusRow, GridUnitType::Star, 1);
    AddCol(statusRow, GridUnitType::Auto, 0);
    m_bleDetail = TextBlock();
    m_bleDetail.TextWrapping(TextWrapping::Wrap);
    m_bleDetail.VerticalAlignment(VerticalAlignment::Center);
    m_bleDetail.Foreground(secondaryBrush);
    statusRow.Children().Append(m_bleDetail);
    Button reconnectBtn;
    reconnectBtn.Content(box_value(L"应用并重连"));
    reconnectBtn.Click([this](auto const&, auto const&) { SaveConnection(false); });
    Grid::SetColumn(reconnectBtn, 1);
    statusRow.Children().Append(reconnectBtn);
    m_companionTokenSection.Children().Append(statusRow);
    tab.Children().Append(m_companionTokenSection);

    StackPanel micPanel;
    micPanel.Spacing(6);
    TextBlock micHelp;
    micHelp.Text(L"机身麦克风 · 安装 USB 麦克风组件后，在录音应用选择 Redmi G Pro 27U Microphone。录音流开启时接收，点击停止将移除虚拟设备。仅有 VB-CABLE 时会持续接收。");
    micHelp.TextWrapping(TextWrapping::Wrap);
    micHelp.FontSize(12);
    micPanel.Children().Append(micHelp);
    PasswordBox micCode;
    micCode.PlaceholderText(L"独立麦克风配对码（32 位，已配对可留空）");
    micCode.MaxLength(48);
    micPanel.Children().Append(micCode);
    Button probeMic;
    probeMic.Content(box_value(L"测试传输 10 秒 · 无需驱动，不播放、不保存"));
    probeMic.Click([this,micCode](auto const&,auto const&) {
        auto address = Config::NormalizeLan(std::wstring(m_lanAddressField.Text()));
        m_probe.Start(address.value_or(L""),std::wstring(micCode.Password()));
    });
    micPanel.Children().Append(probeMic);
    StackPanel actionsMic;
    actionsMic.Orientation(Orientation::Horizontal);
    actionsMic.Spacing(8);
    Button connectMic, stopMic, driverMic;
    connectMic.Content(box_value(L"连接麦克风"));
    stopMic.Content(box_value(L"停止接收"));
    driverMic.Content(box_value(L"兼容声卡官网"));
    TextBlock micStatus;
    micStatus.TextWrapping(TextWrapping::Wrap);
    micStatus.Text(hstring(MonitorMic::Status()));
    connectMic.Click([this,micCode](auto const&, auto const&) {
        m_probe.Cancel();
        auto saved = Config::LanAddress();
        auto typed = Config::NormalizeLan(std::wstring(m_lanAddressField.Text()));
        if (!saved || !typed || *saved != *typed || !MonitorMic::Enable(*saved, std::wstring(micCode.Password()))) {
            m_errorInfo.Message(L"请先保存显示器的局域网地址，核对独立麦克风配对码及凭据管理器权限。");
            m_errorInfo.IsOpen(true);
            return;
        }
        micCode.Password(L"");
        ClearError();
    });
    stopMic.Click([this](auto const&, auto const&) { m_probe.Cancel(); MonitorMic::Disable(); });
    driverMic.Click([](auto const&, auto const&) {
        ShellExecuteW(nullptr,L"open",L"https://vb-audio.com/Cable/",nullptr,nullptr,SW_SHOWNORMAL);
    });
    actionsMic.Children().Append(connectMic);
    actionsMic.Children().Append(stopMic);
    actionsMic.Children().Append(driverMic);
    micPanel.Children().Append(actionsMic);
    Button listen;
    listen.Content(box_value(L"录音并回放 5 秒 · 仅测试 Redmi USB 麦克风，不保存"));
    listen.IsEnabled(MonitorMic::Enabled());
    listen.Click([this](auto const&,auto const&){ m_probe.Listen(); });
    micPanel.Children().Append(listen);
    micPanel.Children().Append(micStatus);
    m_lanSection.Children().Append(micPanel);
    m_micTimer = m_window.DispatcherQueue().CreateTimer();
    m_micTimer.Interval(std::chrono::milliseconds(250));
    m_micTimer.Tick([this,micStatus,probeMic,listen](auto const&, auto const&) {
        bool enabled = MonitorMic::Enabled();
        if (probeMic.IsEnabled() == enabled) probeMic.IsEnabled(!enabled);
        if (listen.IsEnabled() != enabled) listen.IsEnabled(enabled);
        auto result = m_probe.Status();
        hstring value(result.empty() ? MonitorMic::Status() : enabled ? MonitorMic::Status()+L"\n"+result : result);
        if (micStatus.Text() != value) micStatus.Text(value);
    });

    // One-Click ADB Companion App Installer Card (shown in LAN & BLE modes)
    m_installCard = Border();
    m_installCard.Background(cardBg);
    m_installCard.BorderBrush(cardBorder);
    m_installCard.BorderThickness(Thickness{ 1, 1, 1, 1 });
    m_installCard.CornerRadius(CornerRadius{ 8, 8, 8, 8 });
    m_installCard.Padding(Thickness{ 12, 10, 12, 10 });

    StackPanel installBox;
    installBox.Spacing(8);
    TextBlock installTitle;
    installTitle.Text(L"通过 ADB 安装或更新电视测试版");
    installTitle.FontSize(13);
    installTitle.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
    installBox.Children().Append(installTitle);

    TextBlock installDesc;
    installDesc.Text(L"首次切换请先关闭旧伴侣的麦克风、局域网、蓝牙与无障碍保活。开启网络 ADB 调试，填入显示器 IP 后安装内置测试版并同步控制码。首次使用需单独配对麦克风。");
    installDesc.FontSize(12);
    installDesc.TextWrapping(TextWrapping::Wrap);
    installDesc.Foreground(secondaryBrush);
    installBox.Children().Append(installDesc);

    Grid installRow;
    installRow.ColumnSpacing(8);
    AddCol(installRow, GridUnitType::Star, 1);
    AddCol(installRow, GridUnitType::Auto, 0);
    AddCol(installRow, GridUnitType::Auto, 0);

    m_installIpField = TextBox();
    m_installIpField.PlaceholderText(L"显示器 IP（如 192.168.1.100）");
    m_installIpField.MaxLength(64);
    m_installIpField.HorizontalAlignment(HorizontalAlignment::Stretch);
    installRow.Children().Append(m_installIpField);

    m_installScanBtn = Button();
    m_installScanBtn.Content(box_value(L"扫描 ADB"));
    m_installScanBtn.Click([this](auto const&, auto const&) { if (OnStartLanScan) OnStartLanScan(); });
    Grid::SetColumn(m_installScanBtn, 1);
    installRow.Children().Append(m_installScanBtn);

    m_installCompanionBtn = Button();
    m_installCompanionBtn.Content(box_value(L"安装或更新"));
    m_installCompanionBtn.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Style>());
    m_installCompanionBtn.Click([this](auto const&, auto const&) {
        if (OnInstallCompanion)
            OnInstallCompanion(Config::WideToUtf8(std::wstring(m_installIpField.Text())));
    });
    Grid::SetColumn(m_installCompanionBtn, 2);
    installRow.Children().Append(m_installCompanionBtn);
    installBox.Children().Append(installRow);

    m_installScanResultsPanel = StackPanel();
    m_installScanResultsPanel.Spacing(4);
    installBox.Children().Append(m_installScanResultsPanel);

    m_installStatusText = TextBlock();
    m_installStatusText.FontSize(12);
    m_installStatusText.TextWrapping(TextWrapping::Wrap);
    m_installStatusText.Foreground(secondaryBrush);
    m_installStatusText.Visibility(Visibility::Collapsed);
    installBox.Children().Append(m_installStatusText);

    m_installCard.Child(installBox);
    tab.Children().Append(m_installCard);

    // ADB section
    m_adbSection = StackPanel();
    m_adbSection.Spacing(10);
    Grid addrRow;
    addrRow.ColumnSpacing(8);
    AddCol(addrRow, GridUnitType::Star, 1);
    AddCol(addrRow, GridUnitType::Auto, 0);

    m_addressField = TextBox();
    m_addressField.Header(box_value(L"显示器 ADB 地址"));
    m_addressField.PlaceholderText(L"例如 192.168.1.100:5555");
    m_addressField.MaxLength(64);
    m_addressField.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_addressField.TextChanged([this](auto const&, auto const&) { ClearError(); });
    addrRow.Children().Append(m_addressField);

    m_scanBtn = Button();
    m_scanBtn.Content(box_value(L"扫描局域网"));
    m_scanBtn.VerticalAlignment(VerticalAlignment::Bottom);
    m_scanBtn.Click([this](auto const&, auto const&) { if (OnStartLanScan) OnStartLanScan(); });
    Grid::SetColumn(m_scanBtn, 1);
    addrRow.Children().Append(m_scanBtn);
    m_adbSection.Children().Append(addrRow);

    m_scanResultsPanel = StackPanel();
    m_scanResultsPanel.Spacing(4);
    m_adbSection.Children().Append(m_scanResultsPanel);

    TextBlock adbHint;
    adbHint.Text(L"在显示器开启「网络 ADB 调试」，端口默认 5555。首次连接请在显示器遥控器上选「始终允许」。");
    adbHint.FontSize(12); adbHint.TextWrapping(TextWrapping::Wrap); adbHint.Foreground(secondaryBrush);
    m_adbSection.Children().Append(adbHint);
    tab.Children().Append(m_adbSection);

    m_errorInfo = InfoBar();
    m_errorInfo.Severity(InfoBarSeverity::Error);
    m_errorInfo.IsClosable(false);
    m_errorInfo.IsOpen(false);
    tab.Children().Append(m_errorInfo);

    StackPanel footerBtns;
    footerBtns.Orientation(Orientation::Horizontal);
    footerBtns.HorizontalAlignment(HorizontalAlignment::Right);
    footerBtns.Spacing(8);
    Button closeBtn;
    closeBtn.Content(box_value(L"关闭"));
    closeBtn.MinWidth(88);
    closeBtn.Click([this](auto const&, auto const&) { Hide(); });
    footerBtns.Children().Append(closeBtn);

    m_saveConnBtn = Button();
    m_saveConnBtn.Content(box_value(L"保存连接设置"));
    m_saveConnBtn.MinWidth(104);
    m_saveConnBtn.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Style>());
    m_saveConnBtn.Click([this](auto const&, auto const&) { SaveConnection(true); });
    footerBtns.Children().Append(m_saveConnBtn);
    tab.Children().Append(footerBtns);

    m_mode.SelectionChanged([this](auto const&, auto const&) { ChangeMode(); });
    m_mode.SelectedIndex(Config::Mode() == Config::ConnectionMode::Bluetooth ? 0 : 1);
    return tab;
}

StackPanel SettingsWindow::BuildPresetsTab()
{
    StackPanel tab;
    tab.Spacing(12);

    // Top action bar
    StackPanel actions;
    actions.Orientation(Orientation::Horizontal);
    actions.Spacing(6);
    auto makeActBtn = [](wchar_t const* text, bool accent = false) {
        Button b;
        b.Content(box_value(text));
        b.FontSize(12);
        b.Padding(Thickness{ 9, 4, 9, 4 });
        if (accent) b.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Style>());
        return b;
    };

    auto snapNewBtn = makeActBtn(L"+ 快照新建", true);
    snapNewBtn.Click([this](auto const&, auto const&) {
        if (OnCapturePreset) OnCapturePreset("新预设");
    });
    actions.Children().Append(snapNewBtn);

    auto updateSlotBtn = makeActBtn(L"覆盖当前槽位");
    updateSlotBtn.Click([this](auto const&, auto const&) {
        if (!m_selectedPresetId.empty() && OnUpdatePresetSlot) OnUpdatePresetSlot(m_selectedPresetId);
    });
    actions.Children().Append(updateSlotBtn);

    auto applyBtn = makeActBtn(L"应用");
    applyBtn.Click([this](auto const&, auto const&) {
        if (!m_selectedPresetId.empty() && OnApplyPreset) OnApplyPreset(m_selectedPresetId);
    });
    actions.Children().Append(applyBtn);

    auto cloneBtn = makeActBtn(L"克隆");
    cloneBtn.Click([this](auto const&, auto const&) {
        if (auto newId = m_store.Clone(m_selectedPresetId))
        {
            m_selectedPresetId = *newId;
            if (OnSavePresetsJson) OnSavePresetsJson(m_store.SaveToJson());
            RebuildPresetList();
        }
    });
    actions.Children().Append(cloneBtn);

    auto upBtn = makeActBtn(L"↑");
    upBtn.Click([this](auto const&, auto const&) {
        if (m_store.MoveUp(m_selectedPresetId))
        {
            if (OnSavePresetsJson) OnSavePresetsJson(m_store.SaveToJson());
            RebuildPresetList();
        }
    });
    actions.Children().Append(upBtn);

    auto dnBtn = makeActBtn(L"↓");
    dnBtn.Click([this](auto const&, auto const&) {
        if (m_store.MoveDown(m_selectedPresetId))
        {
            if (OnSavePresetsJson) OnSavePresetsJson(m_store.SaveToJson());
            RebuildPresetList();
        }
    });
    actions.Children().Append(dnBtn);

    auto delBtn = makeActBtn(L"删除");
    delBtn.Click([this](auto const&, auto const&) {
        if (m_store.Remove(m_selectedPresetId))
        {
            m_selectedPresetId = m_store.Presets().empty() ? "" : m_store.Presets().front().id;
            if (OnSavePresetsJson) OnSavePresetsJson(m_store.SaveToJson());
            RebuildPresetList();
        }
    });
    actions.Children().Append(delBtn);
    tab.Children().Append(actions);

    m_presetList = ListView();
    m_presetList.MaxHeight(130);
    m_presetList.SelectionMode(ListViewSelectionMode::Single);
    m_presetList.SelectionChanged([this](auto const&, auto const&) {
        if (m_syncingEditor) return;
        int idx = m_presetList.SelectedIndex();
        if (idx >= 0 && idx < static_cast<int>(m_store.Presets().size()))
            LoadPresetIntoEditor(m_store.Presets()[idx].id);
    });
    tab.Children().Append(m_presetList);

    // Editor Card
    Border editorCard;
    editorCard.CornerRadius(CornerRadius{ 8, 8, 8, 8 });
    editorCard.Padding(Thickness{ 14, 12, 14, 12 });
    editorCard.Background(Application::Current().Resources().Lookup(box_value(L"CardBackgroundFillColorDefaultBrush")).as<Brush>());

    StackPanel ed;
    ed.Spacing(10);

    Grid nameRow;
    nameRow.ColumnSpacing(10);
    AddCol(nameRow, GridUnitType::Star, 1);
    AddCol(nameRow, GridUnitType::Auto, 0);
    m_presetNameBox = TextBox();
    m_presetNameBox.Header(box_value(L"预设名称"));
    nameRow.Children().Append(m_presetNameBox);
    m_showQuickCheck = CheckBox();
    m_showQuickCheck.Content(box_value(L"在托盘首页显示"));
    m_showQuickCheck.VerticalAlignment(VerticalAlignment::Bottom);
    Grid::SetColumn(m_showQuickCheck, 1);
    nameRow.Children().Append(m_showQuickCheck);
    ed.Children().Append(nameRow);

    // Global Hotkey Row
    Grid hkRow;
    hkRow.ColumnSpacing(8);
    AddCol(hkRow, GridUnitType::Star, 1);
    AddCol(hkRow, GridUnitType::Star, 1);
    m_hkModCombo = ComboBox();
    m_hkModCombo.Header(box_value(L"全局快捷键修饰键"));
    m_hkModCombo.HorizontalAlignment(HorizontalAlignment::Stretch);
    for (auto l : { L"未绑定", L"Ctrl + Alt", L"Ctrl + Shift", L"Alt + Shift", L"Win + Shift" })
        m_hkModCombo.Items().Append(box_value(l));
    hkRow.Children().Append(m_hkModCombo);

    m_hkKeyCombo = ComboBox();
    m_hkKeyCombo.Header(box_value(L"快捷键按键"));
    m_hkKeyCombo.HorizontalAlignment(HorizontalAlignment::Stretch);
    for (auto const& kc : KeyChoices()) m_hkKeyCombo.Items().Append(box_value(KeyChoiceLabel(kc.vk)));
    Grid::SetColumn(m_hkKeyCombo, 1);
    hkRow.Children().Append(m_hkKeyCombo);
    ed.Children().Append(hkRow);

    m_edSystemHdr = ComboBox();
    m_edSystemHdr.Header(box_value(L"切换时联动电脑系统 HDR（跨平台预设项）"));
    m_edSystemHdr.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_edSystemHdr.Items().Append(box_value(L"保持当前系统 HDR 状态不变"));
    m_edSystemHdr.Items().Append(box_value(L"切换时自动关闭系统 HDR（进入 SDR）"));
    m_edSystemHdr.Items().Append(box_value(L"切换时自动开启系统 HDR（进入 HDR）"));
    m_edSystemHdr.SelectedIndex(0);
    ed.Children().Append(m_edSystemHdr);

    // Included Parameter Groups
    TextBlock grpLbl;
    grpLbl.Text(L"切换该预设时包含的参数大项：");
    grpLbl.FontSize(12);
    ed.Children().Append(grpLbl);

    Grid grpGrid;
    grpGrid.ColumnSpacing(6);
    for (int i = 0; i < 3; ++i) AddCol(grpGrid, GridUnitType::Star, 1);
    RowDefinition gr0, gr1;
    gr0.Height(GridLength{ 0, GridUnitType::Auto });
    gr1.Height(GridLength{ 0, GridUnitType::Auto });
    grpGrid.RowDefinitions().Append(gr0);
    grpGrid.RowDefinitions().Append(gr1);

    auto makeChk = [this](wchar_t const* text) {
        CheckBox c;
        c.Content(box_value(text));
        c.Checked([this](auto const&, auto const&) {
            if (!m_syncingEditor) UpdatePresetSectionVisibility();
        });
        c.Unchecked([this](auto const&, auto const&) {
            if (!m_syncingEditor) UpdatePresetSectionVisibility();
        });
        return c;
    };
    m_optPicture = makeChk(L"画面参数");   Grid::SetRow(m_optPicture, 0); Grid::SetColumn(m_optPicture, 0); grpGrid.Children().Append(m_optPicture);
    m_optSync    = makeChk(L"320Hz/同步"); Grid::SetRow(m_optSync,    0); Grid::SetColumn(m_optSync,    1); grpGrid.Children().Append(m_optSync);
    m_optGame    = makeChk(L"游戏工具");   Grid::SetRow(m_optGame,    0); Grid::SetColumn(m_optGame,    2); grpGrid.Children().Append(m_optGame);
    m_optLight   = makeChk(L"屏幕灯");     Grid::SetRow(m_optLight,   1); Grid::SetColumn(m_optLight,   0); grpGrid.Children().Append(m_optLight);
    m_optAudio   = makeChk(L"音频设置");   Grid::SetRow(m_optAudio,   1); Grid::SetColumn(m_optAudio,   1); grpGrid.Children().Append(m_optAudio);
    m_optSource  = makeChk(L"信号源");     Grid::SetRow(m_optSource,  1); Grid::SetColumn(m_optSource,  2); grpGrid.Children().Append(m_optSource);
    ed.Children().Append(grpGrid);

    m_emptyOptHint = TextBlock();
    m_emptyOptHint.Text(L"未勾选任何参数大项，勾选上方大项后将在此展开对应详细参数。");
    m_emptyOptHint.FontSize(12);
    m_emptyOptHint.Opacity(0.7);
    m_emptyOptHint.TextWrapping(TextWrapping::Wrap);
    m_emptyOptHint.Visibility(Visibility::Collapsed);
    ed.Children().Append(m_emptyOptHint);

    auto makeSectionCard = [](wchar_t const* title, StackPanel& outBody) {
        Border card;
        card.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
        card.Padding(Thickness{ 12, 10, 12, 10 });
        card.Background(Application::Current().Resources().Lookup(box_value(L"CardBackgroundFillColorSecondaryBrush")).as<Brush>());
        card.Visibility(Visibility::Collapsed);

        outBody = StackPanel();
        outBody.Spacing(8);
        TextBlock hdr;
        hdr.Text(title);
        hdr.FontSize(13);
        hdr.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
        outBody.Children().Append(hdr);
        card.Child(outBody);
        return card;
    };

    auto makeCombo = [](wchar_t const* h, std::vector<std::wstring> const& items) {
        ComboBox cb; cb.Header(box_value(h)); cb.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto const& s : items) cb.Items().Append(box_value(s));
        return cb;
    };
    auto makeToggle = [](wchar_t const* h) {
        ToggleSwitch ts; ts.Header(box_value(h));
        ts.OnContent(box_value(L"开")); ts.OffContent(box_value(L"关"));
        return ts;
    };
    auto makeSliderRow = [](wchar_t const* label, int minVal, int maxVal, int defVal, Slider& outSlider, TextBlock& outText) {
        Grid row; row.ColumnSpacing(8);
        AddCol(row, GridUnitType::Pixel, 64);
        AddCol(row, GridUnitType::Star, 1);
        AddCol(row, GridUnitType::Pixel, 32);
        TextBlock lbl; lbl.Text(label); lbl.FontSize(12); lbl.VerticalAlignment(VerticalAlignment::Center);
        row.Children().Append(lbl);
        outSlider = Slider(); outSlider.Minimum(minVal); outSlider.Maximum(maxVal); outSlider.StepFrequency(1); outSlider.Value(defVal);
        outSlider.IsThumbToolTipEnabled(false); outSlider.VerticalAlignment(VerticalAlignment::Center);
        outText = TextBlock(); outText.Text(std::to_wstring(defVal)); outText.FontSize(12);
        outText.TextAlignment(TextAlignment::Right); outText.VerticalAlignment(VerticalAlignment::Center);
        outSlider.ValueChanged([txt = outText](auto const&, RangeBaseValueChangedEventArgs const& a) {
            txt.Text(std::to_wstring(static_cast<int>(std::lround(a.NewValue()))));
        });
        Grid::SetColumn(outSlider, 1); row.Children().Append(outSlider);
        Grid::SetColumn(outText, 2); row.Children().Append(outText);
        return row;
    };

    // 1. Picture Parameters Section
    StackPanel picBody{ nullptr };
    m_secPicture = makeSectionCard(L"画面参数（SDR / HDR 独立槽位）", picBody);

    Grid slotBar;
    slotBar.ColumnSpacing(8);
    AddCol(slotBar, GridUnitType::Star, 1);
    AddCol(slotBar, GridUnitType::Star, 1);
    m_slotSdrBtn = ToggleButton();
    m_slotSdrBtn.Content(box_value(L"编辑 SDR 画面槽位"));
    m_slotSdrBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_slotSdrBtn.Click([this](auto const&, auto const&) {
        if (!m_editingHdrSlot) { m_slotSdrBtn.IsChecked(true); return; }
        SaveSlotFieldsFromEditor(true);
        m_editingHdrSlot = false;
        LoadSlotFieldsToEditor(false);
    });
    slotBar.Children().Append(m_slotSdrBtn);

    m_slotHdrBtn = ToggleButton();
    m_slotHdrBtn.Content(box_value(L"编辑 HDR 画面槽位"));
    m_slotHdrBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_slotHdrBtn.Click([this](auto const&, auto const&) {
        if (m_editingHdrSlot) { m_slotHdrBtn.IsChecked(true); return; }
        SaveSlotFieldsFromEditor(false);
        m_editingHdrSlot = true;
        LoadSlotFieldsToEditor(true);
    });
    Grid::SetColumn(m_slotHdrBtn, 1);
    slotBar.Children().Append(m_slotHdrBtn);
    picBody.Children().Append(slotBar);

    Grid pRow1; pRow1.ColumnSpacing(8); AddCol(pRow1, GridUnitType::Star, 1); AddCol(pRow1, GridUnitType::Star, 1);
    m_edPicMode = makeCombo(L"画面模式", { L"标准", L"游戏", L"电影" });
    m_edLocalDimming = makeCombo(L"精密控光", { L"关", L"低", L"中", L"高" });
    pRow1.Children().Append(m_edPicMode);
    Grid::SetColumn(m_edLocalDimming, 1); pRow1.Children().Append(m_edLocalDimming);
    picBody.Children().Append(pRow1);

    Grid pRow2; pRow2.ColumnSpacing(8); AddCol(pRow2, GridUnitType::Star, 1); AddCol(pRow2, GridUnitType::Star, 1);
    m_edColorTemp = makeCombo(L"色温", { L"冷色", L"标准", L"暖色", L"原色", L"自定义" });
    m_edColorTemp.SelectionChanged([this](auto const&, auto const&) {
        if (m_edRgbSection)
            m_edRgbSection.Visibility(m_edColorTemp.SelectedIndex() == 4 ? Visibility::Visible : Visibility::Collapsed);
    });
    m_edGamut = makeCombo(L"色域", { L"自动", L"sRGB", L"DCI-P3", L"AdobeRGB", L"BT2020", L"BT709" });
    pRow2.Children().Append(m_edColorTemp);
    Grid::SetColumn(m_edGamut, 1); pRow2.Children().Append(m_edGamut);
    picBody.Children().Append(pRow2);

    m_edRgbSection = StackPanel();
    m_edRgbSection.Spacing(6);
    m_edRgbSection.Visibility(Visibility::Collapsed);
    auto addGain = [&](wchar_t const* title, Slider& s) {
        s = Slider(); s.Header(box_value(title)); s.Minimum(524); s.Maximum(1524); s.StepFrequency(10); s.Value(1024);
        m_edRgbSection.Children().Append(s);
    };
    addGain(L"红增益 (524-1524)", m_edRedGain);
    addGain(L"绿增益 (524-1524)", m_edGreenGain);
    addGain(L"蓝增益 (524-1524)", m_edBlueGain);
    picBody.Children().Append(m_edRgbSection);

    Grid pRow3; pRow3.ColumnSpacing(8); AddCol(pRow3, GridUnitType::Star, 1); AddCol(pRow3, GridUnitType::Star, 1);
    m_edResponse = makeCombo(L"灰阶响应", { L"普通", L"快速", L"高速" });
    m_edMemc = makeCombo(L"运动补偿", { L"关", L"低", L"中", L"高" });
    pRow3.Children().Append(m_edResponse);
    Grid::SetColumn(m_edMemc, 1); pRow3.Children().Append(m_edMemc);
    picBody.Children().Append(pRow3);

    m_edHdrTone = makeCombo(L"HDR 色调映射（仅 HDR 槽位生效）", { L"HGIG", L"层次", L"动态", L"明亮" });
    m_edHdrTone.Visibility(Visibility::Collapsed);
    picBody.Children().Append(m_edHdrTone);

    Grid pSwRow; pSwRow.ColumnSpacing(8); AddCol(pSwRow, GridUnitType::Star, 1); AddCol(pSwRow, GridUnitType::Star, 1);
    m_edLightSensor = makeToggle(L"自动光感");
    m_edDynDef = makeToggle(L"动态清晰度");
    pSwRow.Children().Append(m_edLightSensor);
    Grid::SetColumn(m_edDynDef, 1); pSwRow.Children().Append(m_edDynDef);
    picBody.Children().Append(pSwRow);

    picBody.Children().Append(makeSliderRow(L"亮度", 1, 100, 50, m_edBacklight, m_edBacklightText));

    Expander fineExp;
    fineExp.Header(box_value(L"画面微调（黑色级别 / 对比度 / 饱和度 / 色调 / 锐度）"));
    fineExp.HorizontalAlignment(HorizontalAlignment::Stretch);
    fineExp.HorizontalContentAlignment(HorizontalAlignment::Stretch);
    StackPanel fineBody; fineBody.Spacing(6);
    fineBody.Children().Append(makeSliderRow(L"黑色级别", 0, 100, 50, m_edBlackLevel, m_edBlackLevelText));
    fineBody.Children().Append(makeSliderRow(L"对比度",   0, 100, 50, m_edContrast,   m_edContrastText));
    fineBody.Children().Append(makeSliderRow(L"饱和度",   0, 100, 50, m_edSaturation, m_edSaturationText));
    fineBody.Children().Append(makeSliderRow(L"色调",     0, 100, 50, m_edHue,        m_edHueText));
    fineBody.Children().Append(makeSliderRow(L"锐度",     0, 100, 50, m_edSharpness,  m_edSharpnessText));
    fineExp.Content(fineBody);
    picBody.Children().Append(fineExp);
    ed.Children().Append(m_secPicture);

    // 2. Display Sync (320Hz / FreeSync Pro) Section
    StackPanel syncBody{ nullptr };
    m_secSync = makeSectionCard(L"320Hz / 刷新同步", syncBody);
    Grid syncRow; syncRow.ColumnSpacing(8);
    AddCol(syncRow, GridUnitType::Star, 1); AddCol(syncRow, GridUnitType::Star, 1);
    m_edMode320 = makeToggle(L"320Hz 竞技模式");
    m_edFreesync = makeToggle(L"FreeSync Pro");
    syncRow.Children().Append(m_edMode320);
    Grid::SetColumn(m_edFreesync, 1); syncRow.Children().Append(m_edFreesync);
    syncBody.Children().Append(syncRow);
    ed.Children().Append(m_secSync);

    // 3. Game Tools Section
    StackPanel gameBody{ nullptr };
    m_secGame = makeSectionCard(L"游戏工具", gameBody);

    Grid gRow1; gRow1.ColumnSpacing(8); AddCol(gRow1, GridUnitType::Star, 1); AddCol(gRow1, GridUnitType::Auto, 0);
    m_edCrosshair = makeCombo(L"游戏准星", { L"关", L"准星 1", L"准星 2", L"准星 3", L"准星 4", L"准星 5" });
    m_edDynCrosshair = makeToggle(L"动态准星");
    gRow1.Children().Append(m_edCrosshair);
    Grid::SetColumn(m_edDynCrosshair, 1); gRow1.Children().Append(m_edDynCrosshair);
    gameBody.Children().Append(gRow1);

    Grid gRow2; gRow2.ColumnSpacing(8); AddCol(gRow2, GridUnitType::Star, 1); AddCol(gRow2, GridUnitType::Auto, 0);
    m_edSniperScope = makeCombo(L"狙击镜", { L"关", L"1.1x", L"1.3x", L"1.5x", L"1.7x", L"2.0x" });
    m_edSniperNight = makeToggle(L"狙击夜视");
    gRow2.Children().Append(m_edSniperScope);
    Grid::SetColumn(m_edSniperNight, 1); gRow2.Children().Append(m_edSniperNight);
    gameBody.Children().Append(gRow2);

    Grid gRow3; gRow3.ColumnSpacing(8); AddCol(gRow3, GridUnitType::Star, 1); AddCol(gRow3, GridUnitType::Star, 1);
    m_edFpsCounter = makeCombo(L"FPS 计数器", { L"关", L"刷新率", L"柱状图" });
    m_edGameTimer = makeCombo(L"游戏定时器", { L"关", L"1 分钟", L"5 分钟", L"30 分钟", L"60 分钟" });
    gRow3.Children().Append(m_edFpsCounter);
    Grid::SetColumn(m_edGameTimer, 1); gRow3.Children().Append(m_edGameTimer);
    gameBody.Children().Append(gRow3);

    m_edStopwatch = makeToggle(L"屏幕秒表");
    gameBody.Children().Append(m_edStopwatch);
    ed.Children().Append(m_secGame);

    // 4. Screen Light Section
    StackPanel lightBody{ nullptr };
    m_secLight = makeSectionCard(L"屏幕炫彩灯", lightBody);
    m_edLightMode = makeCombo(L"灯效模式", { L"照明", L"氛围", L"纯色", L"循环", L"关" });
    lightBody.Children().Append(m_edLightMode);
    lightBody.Children().Append(makeSliderRow(L"灯效亮度", 1, 15, 10, m_edLightBright, m_edLightBrightText));
    Grid lRow; lRow.ColumnSpacing(8); AddCol(lRow, GridUnitType::Star, 1); AddCol(lRow, GridUnitType::Star, 1);
    m_edLightTemp = makeCombo(L"照明色温", { L"暖光", L"标准", L"冷白" });
    m_edLightColor = makeCombo(L"纯色预设", { L"青", L"橙", L"绿", L"黄", L"红" });
    lRow.Children().Append(m_edLightTemp);
    Grid::SetColumn(m_edLightColor, 1); lRow.Children().Append(m_edLightColor);
    lightBody.Children().Append(lRow);
    ed.Children().Append(m_secLight);

    // 5. Audio Section
    StackPanel audioBody{ nullptr };
    m_secAudio = makeSectionCard(L"音频设置", audioBody);
    m_edSoundOutput = makeCombo(L"声音输出设备", { L"扬声器", L"HDMI eARC", L"耳机孔" });
    audioBody.Children().Append(m_edSoundOutput);
    audioBody.Children().Append(makeSliderRow(L"音量", 0, 100, 20, m_edVolume, m_edVolumeText));
    m_edMuted = makeToggle(L"静音");
    audioBody.Children().Append(m_edMuted);
    ed.Children().Append(m_secAudio);

    // 6. Input Source Section
    StackPanel sourceBody{ nullptr };
    m_secSource = makeSectionCard(L"信号源", sourceBody);
    m_edSource = makeCombo(L"目标信号源", { L"DP", L"HDMI 1", L"HDMI 2", L"USB-C" });
    sourceBody.Children().Append(m_edSource);
    ed.Children().Append(m_secSource);

    m_presetInfo = InfoBar();
    m_presetInfo.Severity(InfoBarSeverity::Success);
    m_presetInfo.IsOpen(false);
    ed.Children().Append(m_presetInfo);

    Button savePresetBtn;
    savePresetBtn.Content(box_value(L"保存预设修改并注册快捷键"));
    savePresetBtn.HorizontalAlignment(HorizontalAlignment::Right);
    savePresetBtn.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Style>());
    savePresetBtn.Click([this](auto const&, auto const&) { SaveEditorToPreset(); });
    ed.Children().Append(savePresetBtn);

    editorCard.Child(ed);
    tab.Children().Append(editorCard);
    return tab;
}

StackPanel SettingsWindow::BuildSystemTab()
{
    StackPanel tab;
    tab.Spacing(14);

    m_monitorModelCombo = ComboBox();
    m_monitorModelCombo.Header(box_value(L"显示器型号（支持自动识别或手动指定）"));
    m_monitorModelCombo.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_monitorModelCombo.Items().Append(box_value(L"自动识别（推荐）"));
    m_monitorModelCombo.Items().Append(box_value(L"Redmi G Pro 27U (2025 款 · 无 Type-C / eARC)"));
    m_monitorModelCombo.Items().Append(box_value(L"Redmi G Pro 27U (2026 款)"));
    m_monitorModelCombo.Items().Append(box_value(L"Redmi G Pro 32U (2026 款)"));
    m_monitorModelCombo.SelectionChanged([this](auto const&, auto const&) {
        if (m_syncingSystem) return;
        static constexpr char const* kModelKeys[] = { "auto", "27u_2025", "27u_2026", "32u_2026" };
        int idx = m_monitorModelCombo.SelectedIndex();
        if (idx >= 0 && idx < 4)
        {
            Config::SetMonitorModelOverride(kModelKeys[idx]);
            if (OnReloadSettings) OnReloadSettings();
        }
    });
    tab.Children().Append(m_monitorModelCombo);

    m_detectedModelText = TextBlock();
    m_detectedModelText.Text(L"当前自动识别：检测中...");
    m_detectedModelText.FontSize(12);
    m_detectedModelText.Opacity(0.72);
    m_detectedModelText.TextWrapping(TextWrapping::Wrap);
    m_detectedModelText.Margin({ 0, -8, 0, 2 });
    tab.Children().Append(m_detectedModelText);

    m_hdrDisplayCombo = ComboBox();
    m_hdrDisplayCombo.Header(box_value(L"HDR 检测目标显示器"));
    m_hdrDisplayCombo.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_hdrDisplayCombo.SelectionChanged([this](auto const&, auto const&) {
        if (m_syncingSystem) return;
        int idx = m_hdrDisplayCombo.SelectedIndex();
        if (idx <= 0) Config::SetHdrTargetDisplayId(L"");
        else if (idx - 1 < static_cast<int>(m_displays.size()))
            Config::SetHdrTargetDisplayId(m_displays[idx - 1].deviceId);
        if (OnReloadSettings) OnReloadSettings();
    });
    tab.Children().Append(m_hdrDisplayCombo);

    auto makeSwitch = [](wchar_t const* header) {
        ToggleSwitch s; s.Header(box_value(header));
        s.OnContent(box_value(L"开启")); s.OffContent(box_value(L"关闭"));
        return s;
    };

    m_hdrAutoPresetSwitch = makeSwitch(L"Windows 切换 SDR / HDR 时自动应用当前预设对应槽位");
    m_hdrAutoPresetSwitch.Toggled([this](auto const&, auto const&) {
        if (m_syncingSystem) return;
        Config::SetHdrAutoFollowPreset(m_hdrAutoPresetSwitch.IsOn());
        if (OnReloadSettings) OnReloadSettings();
    });
    tab.Children().Append(m_hdrAutoPresetSwitch);

    m_volumeKeyModeCombo = ComboBox();
    m_volumeKeyModeCombo.Header(box_value(L"键盘音量键控制模式"));
    m_volumeKeyModeCombo.HorizontalAlignment(HorizontalAlignment::Stretch);
    m_volumeKeyModeCombo.Items().Append(box_value(L"关闭（仅控制系统音量）"));
    m_volumeKeyModeCombo.Items().Append(box_value(L"直接控制显示器（按住 Alt 临时调系统音量）"));
    m_volumeKeyModeCombo.Items().Append(box_value(L"按住 Alt 控制显示器（直接按正常调系统音量）"));
    m_volumeKeyModeCombo.SelectionChanged([this](auto const&, auto const&) {
        if (m_syncingSystem) return;
        int mode = std::clamp(m_volumeKeyModeCombo.SelectedIndex(), 0, 2);
        if (OnCaptureChanged && OnCaptureChanged(mode))
            Config::SetVolumeKeyCaptureMode(mode);
        else
        {
            m_syncingSystem = true;
            m_volumeKeyModeCombo.SelectedIndex(Config::VolumeKeyCaptureMode());
            m_syncingSystem = false;
        }
    });
    tab.Children().Append(m_volumeKeyModeCombo);

    m_startupSwitch = makeSwitch(L"开机自启动并最小化到系统托盘");
    m_startupSwitch.Toggled([this](auto const&, auto const&) {
        if (m_syncingSystem) return;
        Startup::SetEnabled(m_startupSwitch.IsOn());
    });
    tab.Children().Append(m_startupSwitch);

    m_autoUpdateSwitch = makeSwitch(L"启动时自动检查新版本（USB 测试版）");
    m_autoUpdateSwitch.Toggled([this](auto const&, auto const&) {
        if (m_syncingSystem) return;
        Config::SetAutoCheckUpdates(m_autoUpdateSwitch.IsOn());
    });
    tab.Children().Append(m_autoUpdateSwitch);

    StackPanel updateCard;
    updateCard.Spacing(6);

    StackPanel versionRow;
    versionRow.Orientation(Orientation::Horizontal);
    versionRow.Spacing(8);

    m_versionText = TextBlock();
    m_versionText.Text(hstring(L"当前版本 v" + Config::Utf8ToWide(GPRO_APP_VERSION)));
    m_versionText.FontSize(13);
    m_versionText.VerticalAlignment(VerticalAlignment::Center);
    versionRow.Children().Append(m_versionText);

    m_checkUpdateBtn = Button();
    m_checkUpdateBtn.Content(box_value(L"检查更新"));
    m_checkUpdateBtn.Click([this](auto const&, auto const&) {
        if (OnCheckForUpdates) OnCheckForUpdates();
    });
    versionRow.Children().Append(m_checkUpdateBtn);

    m_downloadUpdateBtn = Button();
    m_downloadUpdateBtn.Content(box_value(L"下载并安装"));
    m_downloadUpdateBtn.Visibility(Visibility::Collapsed);
    m_downloadUpdateBtn.Click([this](auto const&, auto const&) {
        if (OnInstallUpdate) OnInstallUpdate();
    });
    versionRow.Children().Append(m_downloadUpdateBtn);

    updateCard.Children().Append(versionRow);

    m_updateStatusText = TextBlock();
    m_updateStatusText.FontSize(12);
    m_updateStatusText.Opacity(0.75);
    m_updateStatusText.TextWrapping(TextWrapping::Wrap);
    m_updateStatusText.Visibility(Visibility::Collapsed);
    updateCard.Children().Append(m_updateStatusText);

    wchar_t pf[MAX_PATH]{};
    bool hasUsb = SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, pf)) &&
        GetFileAttributesW((std::wstring(pf) + L"\\USBip\\usbip.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
    TextBlock driverNote;
    driverNote.Text(hasUsb ? L"已检测到 USBip 程序。应用更新会保留现有驱动。" :
                             L"未检测到 USBip。需要系统麦克风时请在安装向导中勾选 USB microphone。");
    driverNote.TextWrapping(TextWrapping::Wrap);
    driverNote.FontSize(12);
    updateCard.Children().Append(driverNote);
    tab.Children().Append(updateCard);

    Button diagnose;
    diagnose.Content(box_value(L"一键诊断 · 查看脱敏报告"));
    TextBox report;
    report.Header(box_value(L"仅本地检查，不录音、不上传。可选中文字复制。"));
    report.IsReadOnly(true);
    report.AcceptsReturn(true);
    report.TextWrapping(TextWrapping::Wrap);
    report.Visibility(Visibility::Collapsed);
    diagnose.Click([this,report](auto const& sender,auto const&) {
        RunDiagnostic(sender.template as<Button>(),report,m_lastSnapshot.online);
    });
    tab.Children().Append(diagnose);
    tab.Children().Append(report);

    Button openLogsBtn;
    openLogsBtn.Content(box_value(L"打开操作日志目录"));
    openLogsBtn.Click([](auto const&, auto const&) {
        ShellExecuteW(nullptr, L"open", Log::DirectoryPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });
    tab.Children().Append(openLogsBtn);

    return tab;
}

void SettingsWindow::SelectTab(int index)
{
    m_activeTab = std::clamp(index, 0, 2);
    if (m_activeTab != 0) m_probe.Cancel();
    UpdateMicTimer();
    for (int i = 0; i < 3; ++i)
    {
        bool act = (i == m_activeTab);
        m_tabButtons[i].IsChecked(act);
        m_tabPanels[i].Visibility(act ? Visibility::Visible : Visibility::Collapsed);
    }
    if (m_activeTab == 2) RefreshDisplaysList();
    ResizeToContent();
}

void SettingsWindow::ApplyTheme()
{
    m_root.Background(Ui::Brush(Ui::Rgba(0, 0, 0, 0)));
    BOOL dark = m_root.ActualTheme() == ElementTheme::Dark;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

void SettingsWindow::ClearError()
{
    if (m_errorInfo && m_errorInfo.IsOpen()) { m_errorInfo.IsOpen(false); ResizeToContent(); }
}

void SettingsWindow::ChangeMode()
{
    int idx = m_mode.SelectedIndex();
    bool lan = (idx == 0);
    bool ble = (idx == 1);
    bool adb = (idx == 2);
    if (!lan) m_probe.Cancel();
    UpdateMicTimer();
    if (m_lanSection) m_lanSection.Visibility(lan ? Visibility::Visible : Visibility::Collapsed);
    if (m_bleSection) m_bleSection.Visibility(ble ? Visibility::Visible : Visibility::Collapsed);
    if (m_companionTokenSection) m_companionTokenSection.Visibility((lan || ble) ? Visibility::Visible : Visibility::Collapsed);
    if (m_installCard) m_installCard.Visibility((lan || ble) ? Visibility::Visible : Visibility::Collapsed);
    if (m_adbSection) m_adbSection.Visibility(adb ? Visibility::Visible : Visibility::Collapsed);
    m_errorInfo.IsOpen(false);
    ResizeToContent();
}

void SettingsWindow::SaveConnection(bool close)
{
    auto err = [this](wchar_t const* msg) { m_errorInfo.Message(msg); m_errorInfo.IsOpen(true); ResizeToContent(); };
    int idx = m_mode.SelectedIndex();
    bool ok = false;
    if (idx == 0)
    {
        auto addr = Config::NormalizeLan(std::wstring(m_lanAddressField.Text()));
        if (!addr) { err(L"请输入有效的局域网 IPv4 地址（端口默认 27892）。"); return; }
        std::wstring token(m_tokenField.Password());
        if (!Ble::AuthLineUtf8(Config::WideToUtf8(token))) { err(L"Token 需为 1–113 字节且不含控制字符。"); return; }
        ok = Config::SetLanAddress(*addr) && Config::SetBleToken(token) && Config::SetMode(Config::ConnectionMode::Lan);
    }
    else if (idx == 1)
    {
        std::wstring token(m_tokenField.Password());
        if (!Ble::AuthLineUtf8(Config::WideToUtf8(token))) { err(L"Token 需为 1–113 字节且不含控制字符。"); return; }
        ok = Config::SetBleToken(token) && Config::SetMode(Config::ConnectionMode::Bluetooth);
    }
    else
    {
        auto addr = Config::Normalize(std::wstring(m_addressField.Text()));
        if (!addr) { err(L"请输入有效的 IPv4 地址，端口 1–65535。"); return; }
        ok = Config::SetDeviceAddress(*addr) && Config::SetMode(Config::ConnectionMode::Adb);
    }
    if (!ok) { err(L"无法保存设置，请稍后重试。"); return; }
    if (OnSaved) OnSaved();
    if (close) Hide();
}

void SettingsWindow::ApplyState(
    TrayProtocol::Snapshot const& state,
    std::string const& presetsJson,
    std::string const& scanResultsJson)
{
    m_lastSnapshot = state;
    if (m_detectedModelText)
    {
        std::wstring detail(state.detectedModelDetail);
        if (detail.empty()) detail = L"检测中...";
        m_detectedModelText.Text(hstring(L"当前自动识别：" + detail));
    }
    if (m_versionText && state.currentVersion[0] != L'\0')
    {
        m_versionText.Text(hstring(L"当前版本 v" + std::wstring(state.currentVersion)));
    }
    if (m_checkUpdateBtn)
    {
        bool checking = (state.updateStatus == static_cast<int>(GProUpdate::Status::Checking));
        m_checkUpdateBtn.IsEnabled(!checking && state.updateStatus != static_cast<int>(GProUpdate::Status::Downloading));
        m_checkUpdateBtn.Content(box_value(checking ? L"检查中…" : L"检查更新"));
    }
    if (m_downloadUpdateBtn)
    {
        bool available = (state.updateStatus == static_cast<int>(GProUpdate::Status::Available));
        m_downloadUpdateBtn.Visibility(available ? Visibility::Visible : Visibility::Collapsed);
    }
    if (m_updateStatusText)
    {
        std::wstring msg(state.updateMessage);
        if (msg.empty())
        {
            m_updateStatusText.Visibility(Visibility::Collapsed);
        }
        else
        {
            m_updateStatusText.Text(hstring(msg));
            m_updateStatusText.Visibility(Visibility::Visible);
        }
    }
    if (m_bleDetail)
    {
        if (state.lan)
            m_bleDetail.Text(hstring(L"局域网状态：" + Ble::Detail(state.bleStatus, state.bleError, state.bleCommand, true)));
        else if (state.bluetooth)
            m_bleDetail.Text(hstring(L"蓝牙状态：" + Ble::Detail(state.bleStatus, state.bleError, state.bleCommand, false)));
        else
            m_bleDetail.Text(L"当前为纯 ADB 模式");
    }
    if (m_discoverLanBtn)
    {
        m_discoverLanBtn.IsEnabled(!state.scanningLan);
        m_discoverLanBtn.Content(box_value(state.scanningLan ? L"发现中…" : L"自动发现"));
    }
    if (m_scanBtn)
    {
        m_scanBtn.IsEnabled(!state.scanningLan);
        m_scanBtn.Content(box_value(state.scanningLan ? L"扫描中…" : L"扫描局域网"));
    }
    if (m_installScanBtn)
    {
        m_installScanBtn.IsEnabled(!state.scanningLan && !state.installingCompanion);
        m_installScanBtn.Content(box_value(state.scanningLan ? L"扫描中…" : L"扫描 ADB"));
    }
    if (m_installCompanionBtn)
    {
        m_installCompanionBtn.IsEnabled(!state.installingCompanion);
        m_installCompanionBtn.Content(box_value(state.installingCompanion ? L"安装中…" : L"安装或更新"));
    }
    std::wstring installStatus(state.installStatus);
    if (m_installStatusText && installStatus != m_lastInstallStatus)
    {
        m_lastInstallStatus = installStatus;
        if (installStatus.empty())
        {
            m_installStatusText.Visibility(Visibility::Collapsed);
        }
        else
        {
            m_installStatusText.Text(hstring(installStatus));
            m_installStatusText.Visibility(Visibility::Visible);
            if (installStatus.rfind(L"安装成功", 0) == 0)
            {
                if (m_lanAddressField) m_lanAddressField.Text(Config::LanAddress().value_or(L""));
                if (m_tokenField) m_tokenField.Password(Config::BleToken());
            }
            ResizeToContent();
        }
    }
    if (!presetsJson.empty() && presetsJson != m_lastPresetsJson)
    {
        m_lastPresetsJson = presetsJson;
        m_store.LoadFromJson(presetsJson);
        RebuildPresetList();
    }
    if (scanResultsJson != m_lastScanJson)
    {
        m_lastScanJson = scanResultsJson;
        RebuildScanResults(scanResultsJson);
    }
}

void SettingsWindow::RebuildScanResults(std::string const& json)
{
    if (m_scanResultsPanel) m_scanResultsPanel.Children().Clear();
    if (m_lanScanResultsPanel) m_lanScanResultsPanel.Children().Clear();
    if (m_installScanResultsPanel) m_installScanResultsPanel.Children().Clear();

    bool isLanDiscovery = json.find("\"kind\":\"lan\"") != std::string::npos;
    size_t pos = 0;
    while ((pos = json.find("\"ip\":\"", pos)) != std::string::npos)
    {
        pos += 6;
        auto endIp = json.find('"', pos);
        if (endIp == std::string::npos) break;
        std::string ip = json.substr(pos, endIp - pos);
        std::string model = isLanDiscovery ? "GProControl 伴侣" : "ADB 设备";
        auto mPos = json.find("\"model\":\"", endIp);
        if (mPos != std::string::npos)
        {
            mPos += 9;
            auto endM = json.find('"', mPos);
            if (endM != std::string::npos) model = json.substr(mPos, endM - mPos);
        }
        std::wstring ipW = Config::Utf8ToWide(ip);
        std::wstring label = L"发现设备：" + ipW + L" (" + Config::Utf8ToWide(model) + L") — 点击填入";

        if (isLanDiscovery)
        {
            if (m_lanScanResultsPanel)
            {
                Button itemBtn;
                itemBtn.Content(box_value(label));
                itemBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
                itemBtn.Click([this, ipW](auto const&, auto const&) {
                    if (m_lanAddressField) m_lanAddressField.Text(ipW + L":27892");
                });
                m_lanScanResultsPanel.Children().Append(itemBtn);
            }
        }
        else
        {
            if (m_scanResultsPanel)
            {
                Button itemBtn;
                itemBtn.Content(box_value(label));
                itemBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
                itemBtn.Click([this, ipW](auto const&, auto const&) {
                    if (m_addressField) m_addressField.Text(ipW);
                });
                m_scanResultsPanel.Children().Append(itemBtn);
            }
            if (m_installScanResultsPanel)
            {
                Button itemBtn;
                itemBtn.Content(box_value(label));
                itemBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
                itemBtn.Click([this, ipW](auto const&, auto const&) {
                    if (m_installIpField) m_installIpField.Text(ipW);
                });
                m_installScanResultsPanel.Children().Append(itemBtn);
            }
        }
        pos = endIp + 1;
    }
    ResizeToContent();
}

void SettingsWindow::RebuildPresetList()
{
    m_syncingEditor = true;
    m_presetList.Items().Clear();
    int selectIdx = -1;
    auto const& presets = m_store.Presets();
    for (size_t i = 0; i < presets.size(); ++i)
    {
        auto const& p = presets[i];
        std::wstring row = Config::Utf8ToWide(p.name);
        if (p.sdrPicture.populated && p.hdrPicture.populated) row += L"  [SDR+HDR]";
        else if (p.hdrPicture.populated) row += L"  [HDR]";
        else if (p.sdrPicture.populated) row += L"  [SDR]";
        if (!p.hotkey.Empty()) row += L"  (" + Config::Utf8ToWide(p.hotkey.FormatUtf8()) + L")";
        m_presetList.Items().Append(box_value(row));
        if (p.id == m_selectedPresetId) selectIdx = static_cast<int>(i);
    }
    if (selectIdx < 0 && !presets.empty())
    {
        selectIdx = 0;
        m_selectedPresetId = presets.front().id;
    }
    if (selectIdx >= 0) m_presetList.SelectedIndex(selectIdx);
    m_syncingEditor = false;
    if (!m_selectedPresetId.empty()) LoadPresetIntoEditor(m_selectedPresetId);
}

void SettingsWindow::LoadPresetIntoEditor(std::string const& id)
{
    auto const* p = m_store.FindById(id);
    if (!p) return;
    m_selectedPresetId = id;
    m_syncingEditor = true;
    m_presetNameBox.Text(Config::Utf8ToWide(p->name));
    m_showQuickCheck.IsChecked(p->showInQuickPanel);
    m_optPicture.IsChecked(p->options.picture);
    m_optSync.IsChecked(p->options.displaySync);
    m_optGame.IsChecked(p->options.gameTools);
    m_optLight.IsChecked(p->options.screenLight);
    m_optAudio.IsChecked(p->options.audio);
    m_optSource.IsChecked(p->options.inputSource);

    int modIdx = 0;
    for (int i = 0; i < 5; ++i) if (kModChoices[i] == p->hotkey.modifiers) { modIdx = i; break; }
    m_hkModCombo.SelectedIndex(modIdx);
    int keyIdx = 0;
    auto const& keys = KeyChoices();
    for (size_t i = 0; i < keys.size(); ++i) if (keys[i].vk == p->hotkey.vkCode) { keyIdx = static_cast<int>(i); break; }
    m_hkKeyCombo.SelectedIndex(keyIdx);
    if (m_edSystemHdr)
        m_edSystemHdr.SelectedIndex(std::clamp(static_cast<int>(p->systemHdr), 0, 2));

    auto sharedOr = [&](char const* k, int def) {
        auto it = p->sharedValues.find(k);
        return it != p->sharedValues.end() ? it->second : def;
    };

    // Display Sync (320Hz / FreeSync Pro)
    m_edMode320.IsOn(sharedOr("mode_320", 0) == 1);
    m_edFreesync.IsOn(sharedOr("freesync", 0) == 1);

    // Game Tools
    m_edCrosshair.SelectedIndex(IndexOf(kCrosshairValues, sharedOr("crosshair", 0)));
    m_edDynCrosshair.IsOn(sharedOr("dynamic_crosshair", 0) == 1);
    m_edSniperScope.SelectedIndex(IndexOf(kSniperValues, sharedOr("sniper_scope", 0)));
    m_edSniperNight.IsOn(sharedOr("sniper_night", 0) == 1);
    m_edFpsCounter.SelectedIndex(IndexOf(kFpsValues, sharedOr("fps_counter", 0)));
    m_edGameTimer.SelectedIndex(IndexOf(kTimerValues, sharedOr("game_timer", 0)));
    m_edStopwatch.IsOn(sharedOr("stopwatch", 0) == 1);

    // Screen Light
    m_edLightMode.SelectedIndex(std::clamp(sharedOr("light_mode", 4), 0, 4));
    int lb = std::clamp(sharedOr("light_brightness", 9), 0, 14) + 1;
    m_edLightBright.Value(lb);
    m_edLightBrightText.Text(std::to_wstring(lb));
    m_edLightTemp.SelectedIndex(std::clamp(sharedOr("light_temp", 1), 0, 2));
    m_edLightColor.SelectedIndex(std::clamp(sharedOr("light_color", 0), 0, 4));

    // Audio & Source
    m_edSoundOutput.SelectedIndex(IndexOf(kSoundOutputs, sharedOr("sound_output", 0)));
    m_edSource.SelectedIndex(IndexOf(kSources, sharedOr("source", 29)));
    int vol = std::clamp(sharedOr("volume", 20), 0, 100);
    m_edVolume.Value(vol);
    m_edVolumeText.Text(std::to_wstring(vol));
    m_edMuted.IsOn(sharedOr("muted", 0) == 1);

    m_syncingEditor = false;
    LoadSlotFieldsToEditor(m_editingHdrSlot);
    UpdatePresetSectionVisibility();
}

void SettingsWindow::UpdatePresetSectionVisibility()
{
    auto isChecked = [](CheckBox const& box) {
        if (!box) return false;
        auto v = box.IsChecked();
        return v && v.Value();
    };
    bool pic = isChecked(m_optPicture);
    bool sync = isChecked(m_optSync);
    bool game = isChecked(m_optGame);
    bool light = isChecked(m_optLight);
    bool audio = isChecked(m_optAudio);
    bool source = isChecked(m_optSource);

    if (m_secPicture) m_secPicture.Visibility(pic ? Visibility::Visible : Visibility::Collapsed);
    if (m_secSync)    m_secSync.Visibility(sync ? Visibility::Visible : Visibility::Collapsed);
    if (m_secGame)    m_secGame.Visibility(game ? Visibility::Visible : Visibility::Collapsed);
    if (m_secLight)   m_secLight.Visibility(light ? Visibility::Visible : Visibility::Collapsed);
    if (m_secAudio)   m_secAudio.Visibility(audio ? Visibility::Visible : Visibility::Collapsed);
    if (m_secSource)  m_secSource.Visibility(source ? Visibility::Visible : Visibility::Collapsed);
    if (m_emptyOptHint)
    {
        bool any = pic || sync || game || light || audio || source;
        m_emptyOptHint.Visibility(any ? Visibility::Collapsed : Visibility::Visible);
    }
    if (m_appWindow && m_appWindow.IsVisible()) ResizeToContent();
}

void SettingsWindow::LoadSlotFieldsToEditor(bool hdrSlot)
{
    auto const* p = m_store.FindById(m_selectedPresetId);
    if (!p) return;
    m_slotSdrBtn.IsChecked(!hdrSlot);
    m_slotHdrBtn.IsChecked(hdrSlot);
    auto const& vals = hdrSlot ? p->hdrPicture.values : p->sdrPicture.values;

    auto getOr = [&](char const* k, int def) {
        auto it = vals.find(k);
        return it != vals.end() ? it->second : def;
    };

    int pm = getOr("picture_mode", hdrSlot ? 18 : 14);
    auto primary = GPro::PrimaryPictureMode(pm).value_or(14);
    m_edPicMode.SelectedIndex(primary == 10 ? 1 : primary == 9 ? 2 : 0);

    m_edLocalDimming.SelectedIndex(std::clamp(getOr("local_dimming", hdrSlot ? 2 : 0), 0, 3));

    int ct = getOr("color_temp", 1);
    m_edColorTemp.SelectedIndex(IndexOf(kColorTemps, ct, 1));
    m_edRgbSection.Visibility(ct == 3 ? Visibility::Visible : Visibility::Collapsed);
    m_edRedGain.Value(std::clamp(getOr("red_gain", 1024), 524, 1524));
    m_edGreenGain.Value(std::clamp(getOr("green_gain", 1024), 524, 1524));
    m_edBlueGain.Value(std::clamp(getOr("blue_gain", 1024), 524, 1524));

    m_edGamut.SelectedIndex(IndexOf(kGamuts, getOr("gamut", 0), 0));
    m_edResponse.SelectedIndex(IndexOf(kResponses, getOr("response_time", 2), 1));
    m_edMemc.SelectedIndex(IndexOf(kMemcValues, getOr("memc", 0), 0));

    m_edHdrTone.Visibility(hdrSlot ? Visibility::Visible : Visibility::Collapsed);
    m_edHdrTone.SelectedIndex(IndexOf(kHdrToneValues, getOr("hdr_tone_mapping", 0), 0));

    m_edLightSensor.IsOn(getOr("light_sensor", 0) == 1);
    m_edDynDef.Visibility(m_lastSnapshot.hasDynamicDefinition ? Visibility::Visible : Visibility::Collapsed);
    m_edDynDef.IsOn(getOr("dynamic_definition", 0) == 1);

    auto setSlider = [](Slider const& s, TextBlock const& t, int v) {
        s.Value(v);
        t.Text(std::to_wstring(v));
    };
    setSlider(m_edBacklight,  m_edBacklightText,  std::clamp(getOr("backlight", hdrSlot ? 80 : 50), 1, 100));
    setSlider(m_edBlackLevel, m_edBlackLevelText, std::clamp(getOr("black_level", 50), 0, 100));
    setSlider(m_edContrast,   m_edContrastText,   std::clamp(getOr("contrast", 50), 0, 100));
    setSlider(m_edSaturation, m_edSaturationText, std::clamp(getOr("saturation", 50), 0, 100));
    setSlider(m_edHue,        m_edHueText,        std::clamp(getOr("hue", 50), 0, 100));
    setSlider(m_edSharpness,  m_edSharpnessText,  std::clamp(getOr("sharpness", 1), 0, 100));
}

void SettingsWindow::SaveSlotFieldsFromEditor(bool hdrSlot)
{
    auto* p = m_store.FindById(m_selectedPresetId);
    if (!p) return;
    auto& slot = hdrSlot ? p->hdrPicture : p->sdrPicture;
    slot.populated = true;
    int pmIdx = std::clamp(m_edPicMode.SelectedIndex(), 0, 2);
    slot.values["picture_mode"] = hdrSlot ? kHdrModes[pmIdx] : kSdrModes[pmIdx];
    slot.values["local_dimming"] = std::clamp(m_edLocalDimming.SelectedIndex(), 0, 3);
    int ct = kColorTemps[std::clamp(m_edColorTemp.SelectedIndex(), 0, 4)];
    slot.values["color_temp"] = ct;
    if (ct == 3)
    {
        slot.values["red_gain"] = std::clamp(static_cast<int>(std::lround(m_edRedGain.Value())), 524, 1524);
        slot.values["green_gain"] = std::clamp(static_cast<int>(std::lround(m_edGreenGain.Value())), 524, 1524);
        slot.values["blue_gain"] = std::clamp(static_cast<int>(std::lround(m_edBlueGain.Value())), 524, 1524);
    }
    slot.values["gamut"] = kGamuts[std::clamp(m_edGamut.SelectedIndex(), 0, 5)];
    slot.values["response_time"] = kResponses[std::clamp(m_edResponse.SelectedIndex(), 0, 2)];
    slot.values["memc"] = kMemcValues[std::clamp(m_edMemc.SelectedIndex(), 0, 3)];
    if (hdrSlot)
        slot.values["hdr_tone_mapping"] = kHdrToneValues[std::clamp(m_edHdrTone.SelectedIndex(), 0, 3)];
    slot.values["light_sensor"] = m_edLightSensor.IsOn() ? 1 : 0;
    slot.values["dynamic_definition"] = m_edDynDef.IsOn() ? 1 : 0;
    slot.values["backlight"] = std::clamp(static_cast<int>(std::lround(m_edBacklight.Value())), 1, 100);
    slot.values["black_level"] = std::clamp(static_cast<int>(std::lround(m_edBlackLevel.Value())), 0, 100);
    slot.values["contrast"] = std::clamp(static_cast<int>(std::lround(m_edContrast.Value())), 0, 100);
    slot.values["saturation"] = std::clamp(static_cast<int>(std::lround(m_edSaturation.Value())), 0, 100);
    slot.values["hue"] = std::clamp(static_cast<int>(std::lround(m_edHue.Value())), 0, 100);
    slot.values["sharpness"] = std::clamp(static_cast<int>(std::lround(m_edSharpness.Value())), 0, 100);
}

void SettingsWindow::SaveEditorToPreset()
{
    auto* p = m_store.FindById(m_selectedPresetId);
    if (!p) return;
    auto nameUtf8 = Config::WideToUtf8(std::wstring(m_presetNameBox.Text()));
    if (!nameUtf8.empty()) p->name = nameUtf8;
    auto checked = [](CheckBox const& box) {
        auto v = box.IsChecked();
        return v && v.Value();
    };
    p->showInQuickPanel    = checked(m_showQuickCheck);
    p->options.picture     = checked(m_optPicture);
    p->options.displaySync = checked(m_optSync);
    p->options.gameTools   = checked(m_optGame);
    p->options.screenLight = checked(m_optLight);
    p->options.audio       = checked(m_optAudio);
    p->options.inputSource = checked(m_optSource);

    int modIdx = std::clamp(m_hkModCombo.SelectedIndex(), 0, 4);
    int keyIdx = std::clamp(m_hkKeyCombo.SelectedIndex(), 0, static_cast<int>(KeyChoices().size()) - 1);
    p->hotkey.modifiers = kModChoices[modIdx];
    p->hotkey.vkCode = (modIdx == 0) ? 0 : KeyChoices()[keyIdx].vk;
    if (m_edSystemHdr)
        p->systemHdr = static_cast<GPro::SystemHdrAction>(std::clamp(m_edSystemHdr.SelectedIndex(), 0, 2));

    // Display Sync
    p->sharedValues["mode_320"] = m_edMode320.IsOn() ? 1 : 0;
    p->sharedValues["freesync"] = m_edFreesync.IsOn() ? 1 : 0;

    // Game Tools
    p->sharedValues["crosshair"] = kCrosshairValues[std::clamp(m_edCrosshair.SelectedIndex(), 0, 5)];
    p->sharedValues["dynamic_crosshair"] = m_edDynCrosshair.IsOn() ? 1 : 0;
    p->sharedValues["sniper_scope"] = kSniperValues[std::clamp(m_edSniperScope.SelectedIndex(), 0, 5)];
    p->sharedValues["sniper_night"] = m_edSniperNight.IsOn() ? 1 : 0;
    p->sharedValues["fps_counter"] = kFpsValues[std::clamp(m_edFpsCounter.SelectedIndex(), 0, 2)];
    p->sharedValues["game_timer"] = kTimerValues[std::clamp(m_edGameTimer.SelectedIndex(), 0, 4)];
    p->sharedValues["stopwatch"] = m_edStopwatch.IsOn() ? 1 : 0;

    // Screen Light
    p->sharedValues["light_mode"] = std::clamp(m_edLightMode.SelectedIndex(), 0, 4);
    p->sharedValues["light_brightness"] = std::clamp(static_cast<int>(std::lround(m_edLightBright.Value())) - 1, 0, 14);
    p->sharedValues["light_temp"] = std::clamp(m_edLightTemp.SelectedIndex(), 0, 2);
    p->sharedValues["light_color"] = std::clamp(m_edLightColor.SelectedIndex(), 0, 4);

    // Audio & Source
    p->sharedValues["sound_output"] = kSoundOutputs[std::clamp(m_edSoundOutput.SelectedIndex(), 0, 2)];
    p->sharedValues["source"] = kSources[std::clamp(m_edSource.SelectedIndex(), 0, 3)];
    p->sharedValues["volume"] = std::clamp(static_cast<int>(std::lround(m_edVolume.Value())), 0, 100);
    p->sharedValues["muted"] = m_edMuted.IsOn() ? 1 : 0;

    SaveSlotFieldsFromEditor(m_editingHdrSlot);

    if (OnSavePresetsJson) OnSavePresetsJson(m_store.SaveToJson());
    RebuildPresetList();
    m_presetInfo.Message(L"预设已保存，全局快捷键已同步更新。");
    m_presetInfo.IsOpen(true);
}

void SettingsWindow::RefreshDisplaysList()
{
    m_syncingSystem = true;
    m_displays = HdrMonitor::EnumerateDisplays();
    m_hdrDisplayCombo.Items().Clear();
    m_hdrDisplayCombo.Items().Append(box_value(L"自动识别小米系显示器（EDID: XMI*）"));
    auto configured = Config::HdrTargetDisplayId();
    int sel = 0;
    for (size_t i = 0; i < m_displays.size(); ++i)
    {
        m_hdrDisplayCombo.Items().Append(box_value(m_displays[i].label));
        if (!configured.empty() && m_displays[i].deviceId == configured) sel = static_cast<int>(i) + 1;
    }
    m_hdrDisplayCombo.SelectedIndex(sel);
    m_syncingSystem = false;
}

void SettingsWindow::SyncSystemSwitches()
{
    m_syncingSystem = true;
    if (m_monitorModelCombo)
    {
        auto model = GPro::ParseMonitorModel(Config::MonitorModelOverride());
        int idx = 0;
        if (model == GPro::MonitorModel::RedmiGPro27U_2025) idx = 1;
        else if (model == GPro::MonitorModel::RedmiGPro27U_2026) idx = 2;
        else if (model == GPro::MonitorModel::RedmiGPro32U_2026) idx = 3;
        m_monitorModelCombo.SelectedIndex(idx);
    }
    if (m_detectedModelText && m_lastSnapshot.detectedModelDetail[0] != L'\0')
    {
        m_detectedModelText.Text(hstring(L"当前自动识别：" + std::wstring(m_lastSnapshot.detectedModelDetail)));
    }
    m_hdrAutoPresetSwitch.IsOn(Config::HdrAutoFollowPreset());
    m_volumeKeyModeCombo.SelectedIndex(Config::VolumeKeyCaptureMode());
    m_startupSwitch.IsOn(Startup::IsEnabled().value_or(false));
    if (m_autoUpdateSwitch) m_autoUpdateSwitch.IsOn(Config::AutoCheckUpdates());
    m_syncingSystem = false;
    RefreshDisplaysList();
}

void SettingsWindow::Show(int initialTab)
{
    SyncSystemSwitches();
    bool wasVisible = m_appWindow.IsVisible();
    if (!wasVisible)
    {
        auto adbAddr = Config::DeviceAddress().value_or(L"");
        auto lanAddr = Config::LanAddress().value_or(L"");
        m_addressField.Text(adbAddr);
        if (m_lanAddressField) m_lanAddressField.Text(lanAddr);
        if (m_installIpField)
        {
            std::wstring ipOnly = !adbAddr.empty() ? adbAddr : lanAddr;
            auto colon = ipOnly.find(L':');
            if (colon != std::wstring::npos) ipOnly = ipOnly.substr(0, colon);
            m_installIpField.Text(ipOnly);
        }
        m_tokenField.Password(Config::BleToken());
        auto mode = Config::Mode();
        int modeIdx = (mode == Config::ConnectionMode::Lan) ? 0 : (mode == Config::ConnectionMode::Bluetooth ? 1 : 2);
        m_mode.SelectedIndex(modeIdx);
        ChangeMode();
        m_errorInfo.IsOpen(false);
        m_presetInfo.IsOpen(false);
        SelectTab(initialTab);
        ResizeToContent();
        CenterOnScreen();
    }
    else
    {
        SelectTab(initialTab);
    }
    m_appWindow.Show();
    UpdateMicTimer();
    m_window.Activate();
    SetForegroundWindow(m_hwnd);
    ResizeToContent();
    if (!wasVisible) CenterOnScreen();
    else EnsureOnScreen();
}

void SettingsWindow::UpdateMicTimer()
{
    if (!m_micTimer) return;
    if (m_appWindow.IsVisible() && m_activeTab == 0 && m_mode.SelectedIndex() == 0)
        m_micTimer.Start();
    else
        m_micTimer.Stop();
}

void SettingsWindow::Hide() { m_micTimer.Stop(); m_probe.Cancel(); m_appWindow.Hide(); }

void SettingsWindow::ResizeToContent()
{
    if (!m_root || !m_appWindow || !m_hwnd) return;
    constexpr float widthDip = 560.0f;
    m_root.Measure({ widthDip, std::numeric_limits<float>::infinity() });
    UINT dpi = GetDpiForWindow(m_hwnd);
    double scale = dpi == 0 ? 1.0 : static_cast<double>(dpi) / 96.0;
    auto height = std::clamp(m_root.DesiredSize().Height, 400.0f, 700.0f);
    MONITORINFO monitor{ sizeof(monitor) };
    if (GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
    {
        float maxH = static_cast<float>((monitor.rcWork.bottom - monitor.rcWork.top) / scale - 60.0);
        height = std::min(height, std::max(320.0f, maxH));
    }
    m_appWindow.ResizeClient({ static_cast<int>(std::ceil(widthDip * scale)), static_cast<int>(std::ceil(height * scale)) });
}

void SettingsWindow::CenterOnScreen()
{
    if (!m_appWindow) return;
    POINT cursor{}; GetCursorPos(&cursor);
    MONITORINFO info{ sizeof(info) };
    if (!GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &info)) return;
    auto size = m_appWindow.Size();
    int x = info.rcWork.left + (info.rcWork.right - info.rcWork.left - size.Width) / 2;
    int y = info.rcWork.top + (info.rcWork.bottom - info.rcWork.top - size.Height) / 2;
    int maxX = std::max<int>(info.rcWork.left, info.rcWork.right - size.Width);
    int maxY = std::max<int>(info.rcWork.top, info.rcWork.bottom - size.Height);
    m_appWindow.Move({ std::clamp(x, static_cast<int>(info.rcWork.left), maxX),
                       std::clamp(y, static_cast<int>(info.rcWork.top), maxY) });
}

void SettingsWindow::EnsureOnScreen()
{
    if (!m_appWindow || !m_hwnd) return;
    MONITORINFO info{ sizeof(info) };
    if (!GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &info)) return;
    auto pos = m_appWindow.Position();
    auto size = m_appWindow.Size();
    int maxX = std::max<int>(info.rcWork.left, info.rcWork.right - size.Width);
    int maxY = std::max<int>(info.rcWork.top, info.rcWork.bottom - size.Height);
    int clampedX = std::clamp(pos.X, static_cast<int>(info.rcWork.left), maxX);
    int clampedY = std::clamp(pos.Y, static_cast<int>(info.rcWork.top), maxY);
    if (clampedX != pos.X || clampedY != pos.Y)
        m_appWindow.Move({ clampedX, clampedY });
}

void SettingsWindow::ScheduleDisplayRelayout()
{
    if (m_relayoutPending) return;
    auto dq = m_window ? m_window.DispatcherQueue() : nullptr;
    if (!dq) return;
    m_relayoutPending = true;
    dq.TryEnqueue([this] {
        m_relayoutPending = false;
        RelayoutForDisplayChange();
    });
}

void SettingsWindow::RelayoutForDisplayChange()
{
    if (!m_appWindow || !m_hwnd || !IsVisible()) return;
    ResizeToContent();
    EnsureOnScreen();
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (m_root) m_root.UpdateLayout();
}
