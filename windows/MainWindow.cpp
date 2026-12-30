#include "pch.h"

#include "MainWindow.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <commctrl.h>
#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>

#include "Config.h"
#include "Log.h"

using namespace winrt;
using namespace winrt::Microsoft::UI;
using namespace winrt::Microsoft::UI::Dispatching;
using namespace winrt::Microsoft::UI::Windowing;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Controls::Primitives;
using namespace winrt::Microsoft::UI::Xaml::Media;

using XamlEllipse   = winrt::Microsoft::UI::Xaml::Shapes::Ellipse;
using XamlRectangle = winrt::Microsoft::UI::Xaml::Shapes::Rectangle;

namespace
{
    bool DebugNoAutoHide()
    {
        wchar_t value[8]{};
        DWORD length = GetEnvironmentVariableW(L"GPRO_NO_AUTO_HIDE", value, static_cast<DWORD>(std::size(value)));
        return length > 0 && value[0] == L'1';
    }

    Thumb FindThumbInTree(DependencyObject const& node)
    {
        int count = VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < count; ++i)
        {
            auto child = VisualTreeHelper::GetChild(node, i);
            if (auto thumb = child.try_as<Thumb>()) return thumb;
            if (auto nested = FindThumbInTree(child)) return nested;
        }
        return nullptr;
    }

    std::wstring FormatInt(double v) { return std::to_wstring(static_cast<int>(std::lround(v))); }

    Button CreateSmallButton(hstring const& text)
    {
        Button button;
        button.Content(box_value(text));
        button.FontSize(12);
        button.Padding(Thickness{ 10, 4, 10, 4 });
        button.MinHeight(30);
        return button;
    }

    void AddColumn(Grid const& grid, GridUnitType type, double value)
    {
        ColumnDefinition def;
        def.Width(GridLength{ value, type });
        grid.ColumnDefinitions().Append(def);
    }

    void AddRow(Grid const& grid, GridUnitType type, double value)
    {
        RowDefinition def;
        def.Height(GridLength{ value, type });
        grid.RowDefinitions().Append(def);
    }

    XamlRectangle CreateDivider()
    {
        XamlRectangle rect;
        rect.Height(1);
        return rect;
    }

    constexpr int kColorTempValues[] = { 0, 1, 2, 8, 3 };
    constexpr int kGamutValues[]     = { 0, 3, 6, 4, 5, 7 };
    constexpr int kResponseValues[]  = { 1, 2, 3 };
    constexpr int kMemcValues[]      = { 0, 1, 2, 3 };
    constexpr int kHdrToneValues[]     = { 0, 1, 2, 3 };
    constexpr int kBlackStretchValues[] = { 0, 1, 2, 3 };
    constexpr int kCrosshairValues[]   = { 0, 1, 2, 3, 4, 5 };
    constexpr int kSniperValues[]    = { 0, 1, 3, 5, 7, 10 };
    constexpr int kFpsValues[]       = { 0, 1, 2 };
    constexpr int kTimerValues[]     = { 0, 60, 300, 1800, 3600 };

    template<size_t N>
    int IndexOfValue(int const (&arr)[N], int value)
    {
        for (size_t i = 0; i < N; ++i) if (arr[i] == value) return static_cast<int>(i);
        return 0;
    }
}

MainWindow::MainWindow(TrayProtocol::Snapshot const& state, SendCommand send, SendParam sendParam)
    : m_state(state), m_send(std::move(send)), m_sendParam(std::move(sendParam))
{
    m_dark = !Ui::SystemUsesLightTheme();
    m_palette = Ui::Palette(m_dark);

    m_window = Window();
    m_window.Title(L"GProControl");
    m_appWindow = m_window.AppWindow();
    check_hresult(m_window.as<IWindowNative>()->get_WindowHandle(&m_hwnd));

    SetupWindow();
    BuildUi();
    CreateCommitTimers();
    WireSliders();
    ApplyPalette();
    SelectTab(0);
    ResizeToFitContent();
}

MainWindow::~MainWindow()
{
    if (m_hwnd)
    {
        RemoveWindowSubclass(m_hwnd, &MainWindow::FrameSubclassProc, 1);
        m_hwnd = nullptr;
    }
}

LRESULT CALLBACK MainWindow::FrameSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR refData)
{
    if (message == WM_NCCALCSIZE) return 0;
    if (message == WM_NCDESTROY)
    {
        RemoveWindowSubclass(window, &MainWindow::FrameSubclassProc, subclassId);
        return DefSubclassProc(window, message, wParam, lParam);
    }
    LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    if (refData && (message == WM_DISPLAYCHANGE || message == WM_DPICHANGED ||
        (message == WM_SETTINGCHANGE && wParam == SPI_SETWORKAREA)))
    {
        reinterpret_cast<MainWindow*>(refData)->ScheduleDisplayRelayout();
    }
    return result;
}

void MainWindow::SetupWindow()
{
    if (!m_appWindow || !m_hwnd) return;
    if (auto presenter = m_appWindow.Presenter().try_as<OverlappedPresenter>())
    {
        presenter.SetBorderAndTitleBar(false, false);
        presenter.IsResizable(false);
        presenter.IsMaximizable(false);
        presenter.IsMinimizable(false);
        presenter.IsAlwaysOnTop(true);
    }

    LONG_PTR exStyle = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    if (DebugNoAutoHide()) exStyle = (exStyle | WS_EX_APPWINDOW) & ~WS_EX_TOOLWINDOW;
    else exStyle = (exStyle | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW;
    SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, exStyle);
    check_bool(SetWindowSubclass(m_hwnd, &MainWindow::FrameSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this)));
    check_bool(SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED));

    DWORD corner = DWMWCP_ROUND;
    m_dwmCorners = SUCCEEDED(DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner)));
    COLORREF borderColor = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));

    m_appWindow.Closing([this](auto const&, AppWindowClosingEventArgs const& args) {
        args.Cancel(true);
        HidePanel();
    });
    m_window.Activated([this](auto const&, WindowActivatedEventArgs const& args) {
        if (args.WindowActivationState() == WindowActivationState::Deactivated && !DebugNoAutoHide())
            HidePanel();
    });
    m_window.SystemBackdrop(DesktopAcrylicBackdrop());
}

void MainWindow::BuildUi()
{
    m_root = Grid();
    m_panelRoot = Border();

    Grid layout;
    AddRow(layout, GridUnitType::Auto, 0); // Header + Tabs
    AddRow(layout, GridUnitType::Star, 1); // Scrollable Tab Content
    AddRow(layout, GridUnitType::Auto, 0); // Footer
    m_panelRoot.Child(layout);

    // Top Header + Segmented Tabs
    m_topArea = StackPanel();
    m_topArea.Spacing(12);
    m_topArea.Padding(Thickness{ 20, 18, 20, 12 });

    Grid header;
    header.ColumnSpacing(8);
    AddColumn(header, GridUnitType::Auto, 0);
    AddColumn(header, GridUnitType::Star, 1);
    AddColumn(header, GridUnitType::Auto, 0);
    AddColumn(header, GridUnitType::Auto, 0);

    m_statusDot = XamlEllipse();
    m_statusDot.Width(9);
    m_statusDot.Height(9);
    m_statusDot.VerticalAlignment(VerticalAlignment::Center);
    header.Children().Append(m_statusDot);

    m_statusText = TextBlock();
    m_statusText.FontSize(12);
    m_statusText.TextWrapping(TextWrapping::Wrap);
    m_statusText.VerticalAlignment(VerticalAlignment::Center);
    Grid::SetColumn(m_statusText, 1);
    header.Children().Append(m_statusText);

    m_hdrBadge = Border();
    m_hdrBadge.CornerRadius(CornerRadius{ 4, 4, 4, 4 });
    m_hdrBadge.Padding(Thickness{ 6, 2, 6, 2 });
    m_hdrBadge.VerticalAlignment(VerticalAlignment::Center);
    m_hdrBadgeText = TextBlock();
    m_hdrBadgeText.FontSize(10);
    m_hdrBadgeText.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
    m_hdrBadgeText.Text(L"SDR");
    m_hdrBadge.Child(m_hdrBadgeText);
    Grid::SetColumn(m_hdrBadge, 2);
    header.Children().Append(m_hdrBadge);

    m_configureButton = CreateSmallButton(L"去设置");
    m_configureButton.Visibility(Visibility::Collapsed);
    m_configureButton.Click([this](auto const&, auto const&) { OpenSettings(false); });
    Grid::SetColumn(m_configureButton, 3);
    header.Children().Append(m_configureButton);
    m_topArea.Children().Append(header);

    // Compact Update Banner (shown only when a newer preview is available and not ignored)
    m_updateBanner = Border();
    m_updateBanner.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
    m_updateBanner.Padding(Thickness{ 10, 6, 8, 6 });
    m_updateBanner.Visibility(Visibility::Collapsed);

    Grid bannerGrid;
    bannerGrid.ColumnSpacing(6);
    AddColumn(bannerGrid, GridUnitType::Star, 1);
    AddColumn(bannerGrid, GridUnitType::Auto, 0);
    AddColumn(bannerGrid, GridUnitType::Auto, 0);

    m_updateBannerText = TextBlock();
    m_updateBannerText.FontSize(12);
    m_updateBannerText.VerticalAlignment(VerticalAlignment::Center);
    m_updateBannerText.TextTrimming(TextTrimming::CharacterEllipsis);
    bannerGrid.Children().Append(m_updateBannerText);

    auto downloadBtn = CreateSmallButton(L"下载并安装");
    downloadBtn.Click([this](auto const&, auto const&) {
        if (m_send) m_send(TrayProtocol::Command::InstallUpdate, 0);
    });
    Grid::SetColumn(downloadBtn, 1);
    bannerGrid.Children().Append(downloadBtn);

    auto ignoreBtn = CreateSmallButton(L"忽略");
    ignoreBtn.Click([this](auto const&, auto const&) {
        if (m_send) m_send(TrayProtocol::Command::IgnoreUpdate, 0);
    });
    Grid::SetColumn(ignoreBtn, 2);
    bannerGrid.Children().Append(ignoreBtn);

    m_updateBanner.Child(bannerGrid);
    m_topArea.Children().Append(m_updateBanner);

    // 4-Tab Segmented Bar
    Grid tabBar;
    tabBar.ColumnSpacing(6);
    wchar_t const* tabTitles[] = { L"快捷", L"画面", L"游戏", L"灯效·遥控" };
    for (int i = 0; i < 4; ++i)
    {
        AddColumn(tabBar, GridUnitType::Star, 1);
        ToggleButton tab;
        tab.Content(box_value(tabTitles[i]));
        tab.FontSize(12);
        tab.HorizontalAlignment(HorizontalAlignment::Stretch);
        tab.Padding(Thickness{ 6, 5, 6, 5 });
        tab.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
        tab.Click([this, i](auto const&, auto const&) { SelectTab(i); });
        Grid::SetColumn(tab, i);
        tabBar.Children().Append(tab);
        m_tabButtons.push_back(tab);
    }
    m_topArea.Children().Append(tabBar);

    auto topDivider = CreateDivider();
    m_dividers.push_back(topDivider);
    m_topArea.Children().Append(topDivider);
    layout.Children().Append(m_topArea);

    // Scrollable Center Content
    m_scroll = ScrollViewer();
    m_scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    m_scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
    m_scroll.MaxHeight(520);

    m_contentHost = StackPanel();
    m_contentHost.Padding(Thickness{ 20, 2, 20, 16 });
    m_tabPanels.push_back(BuildQuickTab());
    m_tabPanels.push_back(BuildPictureTab());
    m_tabPanels.push_back(BuildGameTab());
    m_tabPanels.push_back(BuildLightRemoteTab());
    for (auto const& panel : m_tabPanels) m_contentHost.Children().Append(panel);
    m_scroll.Content(m_contentHost);
    Grid::SetRow(m_scroll, 1);
    layout.Children().Append(m_scroll);

    // Bottom Footer Surface (matching MonitorSwitch screenshot)
    m_footerWrap = StackPanel();
    auto footerDivider = CreateDivider();
    m_dividers.push_back(footerDivider);
    m_footerWrap.Children().Append(footerDivider);

    Grid footer;
    footer.ColumnSpacing(8);
    AddColumn(footer, GridUnitType::Auto, 0);
    AddColumn(footer, GridUnitType::Auto, 0);
    AddColumn(footer, GridUnitType::Star, 1);
    AddColumn(footer, GridUnitType::Auto, 0);

    auto settingsBtn = CreateSmallButton(L"设置与预设…");
    settingsBtn.Click([this](auto const&, auto const&) { OpenSettings(false); });
    footer.Children().Append(settingsBtn);

    auto refreshBtn = CreateSmallButton(L"刷新");
    refreshBtn.Click([this](auto const&, auto const&) { m_send(TrayProtocol::Command::RefreshFull, 0); });
    Grid::SetColumn(refreshBtn, 1);
    footer.Children().Append(refreshBtn);

    auto exitBtn = CreateSmallButton(L"退出");
    exitBtn.Click([this](auto const&, auto const&) { if (OnExit) OnExit(); });
    Grid::SetColumn(exitBtn, 3);
    footer.Children().Append(exitBtn);

    m_footerSurface = Border();
    m_footerSurface.Padding(Thickness{ 20, 12, 20, 12 });
    m_footerSurface.Child(footer);
    m_footerWrap.Children().Append(m_footerSurface);
    Grid::SetRow(m_footerWrap, 2);
    layout.Children().Append(m_footerWrap);

    m_root.Children().Append(m_panelRoot);
    m_window.Content(m_root);

    m_root.Loaded([this](auto const&, auto const&) {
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
    m_root.ActualThemeChanged([this](auto const&, auto const&) {
        m_dark = !Ui::SystemUsesLightTheme();
        m_palette = Ui::Palette(m_dark);
        ApplyPalette();
    });
}

Grid MainWindow::BuildOptionRow(
    std::vector<std::pair<int, std::wstring>> const& items,
    std::vector<OptionButton>& storage,
    std::function<void(int)> onSelect)
{
    Grid row;
    row.ColumnSpacing(6);
    for (size_t i = 0; i < items.size(); ++i)
    {
        AddColumn(row, GridUnitType::Star, 1);
        ToggleButton btn;
        btn.Content(box_value(items[i].second));
        btn.FontSize(12);
        btn.HorizontalAlignment(HorizontalAlignment::Stretch);
        btn.Padding(Thickness{ 4, 6, 4, 6 });
        btn.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
        int val = items[i].first;
        btn.Click([this, onSelect, val](auto const&, auto const&) {
            if (!m_syncingControls && onSelect) onSelect(val);
        });
        Grid::SetColumn(btn, static_cast<int>(i));
        row.Children().Append(btn);
        storage.push_back({ val, btn });
    }
    return row;
}

StackPanel MainWindow::BuildQuickTab()
{
    StackPanel tab;
    tab.Spacing(12);

    // Preset Group Header + Action Chips
    Grid presetHeader;
    presetHeader.ColumnSpacing(6);
    AddColumn(presetHeader, GridUnitType::Star, 1);
    AddColumn(presetHeader, GridUnitType::Auto, 0);
    AddColumn(presetHeader, GridUnitType::Auto, 0);
    AddColumn(presetHeader, GridUnitType::Auto, 0);

    TextBlock presetTitle;
    presetTitle.Text(L"预设组");
    presetTitle.FontSize(12);
    presetTitle.VerticalAlignment(VerticalAlignment::Center);
    m_secondaryTexts.push_back(presetTitle);
    presetHeader.Children().Append(presetTitle);

    m_restoreBaselineBtn = CreateSmallButton(L"还原");
    m_restoreBaselineBtn.FontSize(11);
    m_restoreBaselineBtn.MinHeight(24);
    m_restoreBaselineBtn.Padding(Thickness{ 8, 2, 8, 2 });
    m_restoreBaselineBtn.Visibility(Visibility::Collapsed);
    m_restoreBaselineBtn.Click([this](auto const&, auto const&) {
        m_send(TrayProtocol::Command::RestoreBaseline, 0);
    });
    Grid::SetColumn(m_restoreBaselineBtn, 1);
    presetHeader.Children().Append(m_restoreBaselineBtn);

    auto savePresetBtn = CreateSmallButton(L"+ 保存当前");
    savePresetBtn.FontSize(11);
    savePresetBtn.MinHeight(24);
    savePresetBtn.Padding(Thickness{ 8, 2, 8, 2 });
    savePresetBtn.Click([this](auto const&, auto const&) {
        if (OnCapturePreset) OnCapturePreset("自定义预设");
    });
    Grid::SetColumn(savePresetBtn, 2);
    presetHeader.Children().Append(savePresetBtn);

    auto manageBtn = CreateSmallButton(L"管理");
    manageBtn.FontSize(11);
    manageBtn.MinHeight(24);
    manageBtn.Padding(Thickness{ 8, 2, 8, 2 });
    manageBtn.Click([this](auto const&, auto const&) { OpenSettings(true); });
    Grid::SetColumn(manageBtn, 3);
    presetHeader.Children().Append(manageBtn);
    tab.Children().Append(presetHeader);

    m_presetGrid = Grid();
    m_presetGrid.ColumnSpacing(10);
    m_presetGrid.RowSpacing(8);
    AddColumn(m_presetGrid, GridUnitType::Star, 1);
    AddColumn(m_presetGrid, GridUnitType::Star, 1);
    tab.Children().Append(m_presetGrid);

    auto sectionLabel = [this](wchar_t const* text) {
        TextBlock label;
        label.Text(text);
        label.FontSize(12);
        m_secondaryTexts.push_back(label);
        return label;
    };

    // Brightness & Volume Sliders
    tab.Children().Append(sectionLabel(L"亮度"));
    tab.Children().Append(BuildBacklightRow());

    tab.Children().Append(sectionLabel(L"音量"));
    tab.Children().Append(BuildVolumeRow());

    return tab;
}

void MainWindow::RebuildPresetCards()
{
    m_presetGrid.Children().Clear();
    m_presetGrid.RowDefinitions().Clear();
    m_presetCards.clear();

    std::vector<GPro::PresetGroup const*> visible;
    for (auto const& p : m_presetStore.Presets())
        if (p.showInQuickPanel) visible.push_back(&p);

    int rows = static_cast<int>((visible.size() + 1) / 2);
    for (int r = 0; r < rows; ++r) AddRow(m_presetGrid, GridUnitType::Auto, 0);

    for (size_t i = 0; i < visible.size(); ++i)
    {
        auto const& p = *visible[i];
        ToggleButton btn;
        btn.Height(42);
        btn.HorizontalAlignment(HorizontalAlignment::Stretch);
        btn.HorizontalContentAlignment(HorizontalAlignment::Left);
        btn.Padding(Thickness{ 12, 6, 10, 6 });
        btn.CornerRadius(CornerRadius{ 6, 6, 6, 6 });

        StackPanel inner;
        inner.Orientation(Orientation::Horizontal);
        inner.Spacing(8);
        inner.VerticalAlignment(VerticalAlignment::Center);

        FontIcon ic;
        ic.FontSize(15);
        ic.Glyph(p.id == "fps_game" ? L"\uE7FC" : p.id == "cinema" ? L"\uE714" : p.id == "night" ? L"\uE708" : L"\uE7F4");
        inner.Children().Append(ic);

        TextBlock name;
        name.Text(Config::Utf8ToWide(p.name));
        name.FontSize(12);
        name.TextTrimming(TextTrimming::CharacterEllipsis);
        inner.Children().Append(name);
        btn.Content(inner);

        std::wstring tip = Config::Utf8ToWide(p.name);
        if (!p.hotkey.Empty()) tip += L" (" + Config::Utf8ToWide(p.hotkey.FormatUtf8()) + L")";
        ToolTipService::SetToolTip(btn, box_value(tip));

        std::string id = p.id;
        btn.Click([this, id](auto const&, auto const&) {
            if (!m_syncingControls && OnApplyPreset) OnApplyPreset(id);
        });

        Grid::SetRow(btn, static_cast<int>(i / 2));
        Grid::SetColumn(btn, static_cast<int>(i % 2));
        m_presetGrid.Children().Append(btn);
        m_presetCards.push_back({ id, btn });
    }
}

Grid MainWindow::BuildFineSliderRow(std::wstring const& label, std::string const& key, int minVal, int maxVal, int defaultVal)
{
    Grid row;
    row.ColumnSpacing(8);
    AddColumn(row, GridUnitType::Pixel, 64);
    AddColumn(row, GridUnitType::Star, 1);
    AddColumn(row, GridUnitType::Pixel, 32);

    TextBlock lbl;
    lbl.Text(label);
    lbl.FontSize(12);
    lbl.VerticalAlignment(VerticalAlignment::Center);
    m_secondaryTexts.push_back(lbl);
    row.Children().Append(lbl);

    Slider slider;
    slider.Minimum(minVal);
    slider.Maximum(maxVal);
    slider.StepFrequency(1);
    slider.Value(defaultVal);
    slider.IsThumbToolTipEnabled(false);
    slider.VerticalAlignment(VerticalAlignment::Center);
    Grid::SetColumn(slider, 1);
    row.Children().Append(slider);

    TextBlock valTxt;
    valTxt.Text(std::to_wstring(defaultVal));
    valTxt.FontSize(12);
    valTxt.TextAlignment(TextAlignment::Right);
    valTxt.VerticalAlignment(VerticalAlignment::Center);
    m_secondaryTexts.push_back(valTxt);
    Grid::SetColumn(valTxt, 2);
    row.Children().Append(valTxt);

    slider.ValueChanged([this, key, valTxt](auto const&, RangeBaseValueChangedEventArgs const& args) {
        int v = static_cast<int>(std::lround(args.NewValue()));
        valTxt.Text(std::to_wstring(v));
        if (!m_syncingControls) ScheduleDebouncedParam(key, v);
    });

    m_fineSliders.push_back({ key, slider, valTxt });
    return row;
}

StackPanel MainWindow::BuildPictureTab()
{
    StackPanel tab;
    tab.Spacing(10);

    Grid modeHeader;
    AddColumn(modeHeader, GridUnitType::Star, 1);
    AddColumn(modeHeader, GridUnitType::Auto, 0);
    TextBlock lbl;
    lbl.Text(L"画面模式");
    lbl.FontSize(12);
    m_secondaryTexts.push_back(lbl);
    modeHeader.Children().Append(lbl);

    m_sceneLabel = TextBlock();
    m_sceneLabel.FontSize(11);
    m_sceneLabel.Text(L"--");
    m_secondaryTexts.push_back(m_sceneLabel);
    Grid::SetColumn(m_sceneLabel, 1);
    modeHeader.Children().Append(m_sceneLabel);
    tab.Children().Append(modeHeader);

    tab.Children().Append(BuildOptionRow(
        { { 14, L"标准" }, { 10, L"游戏" }, { 9, L"电影" } },
        m_picModeButtons,
        [this](int v) { m_sendParam("picture_mode", v); }));

    TextBlock ldLbl;
    ldLbl.Text(L"精密控光");
    ldLbl.FontSize(12);
    m_secondaryTexts.push_back(ldLbl);
    tab.Children().Append(ldLbl);
    tab.Children().Append(BuildOptionRow(
        { { 0, L"关" }, { 1, L"低" }, { 2, L"中" }, { 3, L"高" } },
        m_picLdButtons,
        [this](int v) { m_sendParam("local_dimming", v); }));

    auto makeCombo = [&](wchar_t const* headerText, std::vector<std::wstring> const& labels) {
        ComboBox cb;
        cb.Header(box_value(headerText));
        cb.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto const& l : labels) cb.Items().Append(box_value(l));
        return cb;
    };

    Grid row1;
    row1.ColumnSpacing(8);
    AddColumn(row1, GridUnitType::Star, 1);
    AddColumn(row1, GridUnitType::Star, 1);
    m_colorTempCombo = makeCombo(L"色温", { L"冷色", L"标准", L"暖色", L"原色", L"自定义" });
    m_colorTempCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_colorTempCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 5) m_sendParam("color_temp", kColorTempValues[idx]);
    });
    row1.Children().Append(m_colorTempCombo);

    m_gamutCombo = makeCombo(L"色域", { L"自动", L"sRGB", L"DCI-P3", L"AdobeRGB", L"BT2020", L"BT709" });
    m_gamutCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_gamutCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 6) m_sendParam("gamut", kGamutValues[idx]);
    });
    Grid::SetColumn(m_gamutCombo, 1);
    row1.Children().Append(m_gamutCombo);
    tab.Children().Append(row1);

    // Custom RGB gains (visible when colorTemp == 3)
    m_rgbGainsSection = StackPanel();
    m_rgbGainsSection.Spacing(6);
    m_rgbGainsSection.Visibility(Visibility::Collapsed);
    auto commitRgb = [this] {
        if (!m_syncingControls)
        {
            ScheduleDebouncedRgbGains(
                static_cast<int>(m_redGainSlider.Value()),
                static_cast<int>(m_greenGainSlider.Value()),
                static_cast<int>(m_blueGainSlider.Value()));
        }
    };
    auto addGain = [&](wchar_t const* title, Slider& s) {
        s = Slider();
        s.Header(box_value(title));
        s.Minimum(524); s.Maximum(1524); s.StepFrequency(10); s.Value(1024);
        s.ValueChanged([commitRgb](auto const&, auto const&) { commitRgb(); });
        m_rgbGainsSection.Children().Append(s);
    };
    addGain(L"红增益 (524-1524)", m_redGainSlider);
    addGain(L"绿增益 (524-1524)", m_greenGainSlider);
    addGain(L"蓝增益 (524-1524)", m_blueGainSlider);
    tab.Children().Append(m_rgbGainsSection);

    Grid row2;
    row2.ColumnSpacing(8);
    AddColumn(row2, GridUnitType::Star, 1);
    AddColumn(row2, GridUnitType::Star, 1);
    m_responseCombo = makeCombo(L"灰阶响应", { L"普通", L"快速", L"高速" });
    m_responseCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_responseCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 3) m_sendParam("response_time", kResponseValues[idx]);
    });
    row2.Children().Append(m_responseCombo);

    m_memcCombo = makeCombo(L"运动补偿", { L"关", L"低", L"中", L"高" });
    m_memcCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_memcCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 4) m_sendParam("memc", kMemcValues[idx]);
    });
    Grid::SetColumn(m_memcCombo, 1);
    row2.Children().Append(m_memcCombo);
    tab.Children().Append(row2);

    m_hdrToneSection = StackPanel();
    m_hdrToneCombo = makeCombo(L"HDR 色调映射", { L"HGIG", L"层次", L"动态", L"明亮" });
    m_hdrToneCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_hdrToneCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 4) m_sendParam("hdr_tone_mapping", kHdrToneValues[idx]);
    });
    m_hdrToneSection.Children().Append(m_hdrToneCombo);
    m_hdrToneSection.Visibility(Visibility::Collapsed);
    tab.Children().Append(m_hdrToneSection);

    Grid switchRow;
    switchRow.ColumnSpacing(8);
    AddColumn(switchRow, GridUnitType::Star, 1);
    AddColumn(switchRow, GridUnitType::Star, 1);
    m_lightSensorSwitch = ToggleSwitch();
    m_lightSensorSwitch.Header(box_value(L"自动光感"));
    m_lightSensorSwitch.OnContent(box_value(L"开"));
    m_lightSensorSwitch.OffContent(box_value(L"关"));
    m_lightSensorSwitch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("light_sensor", m_lightSensorSwitch.IsOn() ? 1 : 0);
    });
    switchRow.Children().Append(m_lightSensorSwitch);

    m_dynDefSwitch = ToggleSwitch();
    m_dynDefSwitch.Header(box_value(L"动态清晰度"));
    m_dynDefSwitch.OnContent(box_value(L"开"));
    m_dynDefSwitch.OffContent(box_value(L"关"));
    m_dynDefSwitch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("dynamic_definition", m_dynDefSwitch.IsOn() ? 1 : 0);
    });
    Grid::SetColumn(m_dynDefSwitch, 1);
    switchRow.Children().Append(m_dynDefSwitch);
    tab.Children().Append(switchRow);

    tab.Children().Append(BuildFineSliderRow(L"黑色级别", "black_level", 0, 100, 50));
    tab.Children().Append(BuildFineSliderRow(L"对比度",   "contrast",    0, 100, 50));
    tab.Children().Append(BuildFineSliderRow(L"饱和度",   "saturation",  0, 100, 50));
    tab.Children().Append(BuildFineSliderRow(L"色调",     "hue",         0, 100, 50));
    tab.Children().Append(BuildFineSliderRow(L"锐度",     "sharpness",   0, 100, 50));

    auto resetBtn = CreateSmallButton(L"恢复当前画面模式默认");
    resetBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
    resetBtn.Click([this](auto const&, auto const&) { m_send(TrayProtocol::Command::ResetPictureMode, 0); });
    tab.Children().Append(resetBtn);

    return tab;
}

StackPanel MainWindow::BuildGameTab()
{
    StackPanel tab;
    tab.Spacing(10);

    auto makeTwoColRow = [] {
        Grid g;
        g.ColumnSpacing(12);
        AddColumn(g, GridUnitType::Star, 1);
        AddColumn(g, GridUnitType::Star, 1);
        return g;
    };

    Grid syncRow = makeTwoColRow();

    m_mode320Switch = ToggleSwitch();
    m_mode320Switch.Header(box_value(L"320Hz 竞技模式"));
    m_mode320Switch.OnContent(box_value(L"开"));
    m_mode320Switch.OffContent(box_value(L"关"));
    m_mode320Switch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("mode_320", m_mode320Switch.IsOn() ? 1 : 0);
    });
    syncRow.Children().Append(m_mode320Switch);

    m_freesyncSwitch = ToggleSwitch();
    m_freesyncSwitch.Header(box_value(L"FreeSync Pro"));
    m_freesyncSwitch.OnContent(box_value(L"开"));
    m_freesyncSwitch.OffContent(box_value(L"关"));
    m_freesyncSwitch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("freesync", m_freesyncSwitch.IsOn() ? 1 : 0);
    });
    Grid::SetColumn(m_freesyncSwitch, 1);
    syncRow.Children().Append(m_freesyncSwitch);
    tab.Children().Append(syncRow);

    auto makeCombo = [](wchar_t const* h, std::vector<std::wstring> const& items) {
        ComboBox cb;
        cb.Header(box_value(h));
        cb.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto const& s : items) cb.Items().Append(box_value(s));
        return cb;
    };

    Grid chRow = makeTwoColRow();
    m_crosshairCombo = makeCombo(L"游戏准星", { L"关", L"准星 1", L"准星 2", L"准星 3", L"准星 4", L"准星 5" });
    m_crosshairCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_crosshairCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 6) m_sendParam("crosshair", kCrosshairValues[idx]);
    });
    chRow.Children().Append(m_crosshairCombo);

    m_dynCrosshairSwitch = ToggleSwitch();
    m_dynCrosshairSwitch.Header(box_value(L"动态准星"));
    m_dynCrosshairSwitch.OnContent(box_value(L"开"));
    m_dynCrosshairSwitch.OffContent(box_value(L"关"));
    m_dynCrosshairSwitch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("dynamic_crosshair", m_dynCrosshairSwitch.IsOn() ? 1 : 0);
    });
    Grid::SetColumn(m_dynCrosshairSwitch, 1);
    chRow.Children().Append(m_dynCrosshairSwitch);
    tab.Children().Append(chRow);

    Grid snRow = makeTwoColRow();
    m_sniperCombo = makeCombo(L"狙击镜", { L"关", L"1.1x", L"1.3x", L"1.5x", L"1.7x", L"2.0x" });
    m_sniperCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_sniperCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 6) m_sendParam("sniper_scope", kSniperValues[idx]);
    });
    snRow.Children().Append(m_sniperCombo);

    m_sniperNightSwitch = ToggleSwitch();
    m_sniperNightSwitch.Header(box_value(L"狙击夜视"));
    m_sniperNightSwitch.OnContent(box_value(L"开"));
    m_sniperNightSwitch.OffContent(box_value(L"关"));
    m_sniperNightSwitch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("sniper_night", m_sniperNightSwitch.IsOn() ? 1 : 0);
    });
    Grid::SetColumn(m_sniperNightSwitch, 1);
    snRow.Children().Append(m_sniperNightSwitch);
    tab.Children().Append(snRow);

    Grid toolsRow = makeTwoColRow();
    m_fpsCombo = makeCombo(L"FPS 计数器", { L"关", L"刷新率", L"柱状图" });
    m_fpsCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_fpsCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 3) m_sendParam("fps_counter", kFpsValues[idx]);
    });
    toolsRow.Children().Append(m_fpsCombo);

    m_fpsBinarySwitch = ToggleSwitch();
    m_fpsBinarySwitch.Header(box_value(L"FPS 帧率显示"));
    m_fpsBinarySwitch.OnContent(box_value(L"开"));
    m_fpsBinarySwitch.OffContent(box_value(L"关"));
    m_fpsBinarySwitch.Visibility(Visibility::Collapsed);
    m_fpsBinarySwitch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("fps_counter_legacy", m_fpsBinarySwitch.IsOn() ? 1 : 0);
    });
    toolsRow.Children().Append(m_fpsBinarySwitch);

    m_timerCombo = makeCombo(L"游戏定时器", { L"关", L"1 分钟", L"5 分钟", L"30 分钟", L"60 分钟" });
    m_timerCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_timerCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 5) m_sendParam("game_timer", kTimerValues[idx]);
    });
    Grid::SetColumn(m_timerCombo, 1);
    toolsRow.Children().Append(m_timerCombo);
    tab.Children().Append(toolsRow);

    Grid extraRow = makeTwoColRow();
    m_blackStretchCombo = makeCombo(L"暗场增强 Pro", { L"关闭", L"低", L"中", L"高" });
    m_blackStretchCombo.SelectionChanged([this](auto const&, auto const&) {
        int idx = m_blackStretchCombo.SelectedIndex();
        if (!m_syncingControls && idx >= 0 && idx < 4) m_sendParam("black_stretch", kBlackStretchValues[idx]);
    });
    extraRow.Children().Append(m_blackStretchCombo);

    m_stopwatchSwitch = ToggleSwitch();
    m_stopwatchSwitch.Header(box_value(L"屏幕秒表"));
    m_stopwatchSwitch.OnContent(box_value(L"开"));
    m_stopwatchSwitch.OffContent(box_value(L"关"));
    m_stopwatchSwitch.Toggled([this](auto const&, auto const&) {
        if (!m_syncingControls) m_sendParam("stopwatch", m_stopwatchSwitch.IsOn() ? 1 : 0);
    });
    Grid::SetColumn(m_stopwatchSwitch, 1);
    extraRow.Children().Append(m_stopwatchSwitch);
    tab.Children().Append(extraRow);

    return tab;
}

StackPanel MainWindow::BuildLightRemoteTab()
{
    StackPanel tab;
    tab.Spacing(10);

    auto label = [this](wchar_t const* txt) {
        TextBlock t; t.Text(txt); t.FontSize(12); m_secondaryTexts.push_back(t); return t;
    };

    auto applyLight = [this](int mode, int bright, int temp, int color) {
        if (OnSetScreenLight) OnSetScreenLight(mode, bright, temp, color);
    };

    // 26/32U bottom screen light panel
    m_screenLightPanel = StackPanel();
    m_screenLightPanel.Spacing(10);

    m_screenLightPanel.Children().Append(label(L"屏幕炫彩灯模式"));
    m_screenLightPanel.Children().Append(BuildOptionRow(
        { { 0, L"照明" }, { 1, L"氛围" }, { 2, L"纯色" }, { 3, L"七彩" }, { 4, L"关" } },
        m_lightModeButtons,
        [this, applyLight](int m) {
            applyLight(m, m_state.monitor.lightBrightness, m_state.monitor.lightTemp, m_state.monitor.lightColor);
        }));

    m_lightBrightRow = Grid();
    m_lightBrightRow.ColumnSpacing(8);
    AddColumn(m_lightBrightRow, GridUnitType::Pixel, 64);
    AddColumn(m_lightBrightRow, GridUnitType::Star, 1);
    AddColumn(m_lightBrightRow, GridUnitType::Pixel, 28);
    auto bLbl = label(L"灯效亮度");
    bLbl.VerticalAlignment(VerticalAlignment::Center);
    m_lightBrightRow.Children().Append(bLbl);
    m_lightBrightSlider = Slider();
    m_lightBrightSlider.Minimum(1); m_lightBrightSlider.Maximum(15); m_lightBrightSlider.StepFrequency(1);
    m_lightBrightSlider.Value(10); m_lightBrightSlider.IsThumbToolTipEnabled(false);
    m_lightBrightSlider.ValueChanged([this](auto const&, RangeBaseValueChangedEventArgs const& args) {
        int ui = static_cast<int>(std::lround(args.NewValue()));
        if (m_lightBrightValue) m_lightBrightValue.Text(std::to_wstring(ui));
        if (!m_syncingControls)
            ScheduleDebouncedLight(m_state.monitor.lightMode, ui - 1, m_state.monitor.lightTemp, m_state.monitor.lightColor);
    });
    Grid::SetColumn(m_lightBrightSlider, 1);
    m_lightBrightRow.Children().Append(m_lightBrightSlider);
    m_lightBrightValue = label(L"10");
    m_lightBrightValue.TextAlignment(TextAlignment::Right);
    m_lightBrightValue.VerticalAlignment(VerticalAlignment::Center);
    Grid::SetColumn(m_lightBrightValue, 2);
    m_lightBrightRow.Children().Append(m_lightBrightValue);
    m_screenLightPanel.Children().Append(m_lightBrightRow);

    m_lightTempPanel = StackPanel();
    m_lightTempPanel.Spacing(6);
    m_lightTempPanel.Children().Append(label(L"照明色温"));
    m_lightTempPanel.Children().Append(BuildOptionRow(
        { { 2, L"冷白" }, { 1, L"标准" }, { 0, L"暖光" } },
        m_lightTempButtons,
        [this, applyLight](int t) {
            applyLight(0, m_state.monitor.lightBrightness, t, m_state.monitor.lightColor);
        }));
    m_screenLightPanel.Children().Append(m_lightTempPanel);

    m_lightColorPanel = StackPanel();
    m_lightColorPanel.Spacing(6);
    m_lightColorPanel.Children().Append(label(L"纯色预设"));
    m_lightColorPanel.Children().Append(BuildOptionRow(
        { { 0, L"青" }, { 1, L"橙" }, { 2, L"绿" }, { 3, L"黄" }, { 4, L"红" } },
        m_lightColorButtons,
        [this, applyLight](int c) {
            applyLight(2, m_state.monitor.lightBrightness, m_state.monitor.lightTemp, c);
        }));
    m_screenLightPanel.Children().Append(m_lightColorPanel);
    tab.Children().Append(m_screenLightPanel);

    // 25-model 27U back RGB atmosphere light panel
    auto applyBackLight = [this](int mode, int color) {
        if (OnSetBackLight) OnSetBackLight(mode, color);
    };
    m_backLightPanel = StackPanel();
    m_backLightPanel.Spacing(8);
    m_backLightPanel.Visibility(Visibility::Collapsed);

    m_backLightPanel.Children().Append(label(L"背部氛围灯模式"));
    m_backLightPanel.Children().Append(BuildOptionRow(
        { { 0, L"关" }, { 1, L"常亮" }, { 2, L"呼吸" } },
        m_backLightModeButtons,
        [this, applyBackLight](int m) {
            applyBackLight(m, m_state.monitor.backLightColor);
        }));
    m_backLightPanel.Children().Append(BuildOptionRow(
        { { 3, L"七彩梦境" }, { 4, L"七彩跑马灯" }, { 5, L"屏幕同色" } },
        m_backLightModeButtons,
        [this, applyBackLight](int m) {
            applyBackLight(m, m_state.monitor.backLightColor);
        }));

    m_backLightColorPanel = StackPanel();
    m_backLightColorPanel.Spacing(6);
    m_backLightColorPanel.Children().Append(label(L"预设颜色（12 色）"));
    static constexpr struct { int idx; uint8_t r; uint8_t g; uint8_t b; wchar_t const* tip; } kBackColors[12] = {
        {  0, 0x1E, 0x64, 0xFF, L"深蓝" },
        {  1, 0x20, 0x96, 0xFF, L"天蓝" },
        {  2, 0x00, 0xE5, 0xD0, L"青色" },
        {  3, 0x14, 0xE0, 0x50, L"绿色" },
        {  4, 0xFF, 0xF2, 0x75, L"浅黄" },
        {  5, 0xFF, 0xE0, 0x1B, L"黄色" },
        {  6, 0xFF, 0xA5, 0x1F, L"橙黄" },
        {  7, 0xFF, 0x5A, 0x1F, L"橙红" },
        {  8, 0xFF, 0x20, 0x20, L"红色" },
        {  9, 0xFF, 0x2A, 0x85, L"玫红" },
        { 10, 0xD9, 0x46, 0xEF, L"粉紫" },
        { 11, 0x8B, 0x3D, 0xFF, L"紫色" },
    };
    for (int row = 0; row < 2; ++row)
    {
        Grid colorRow;
        colorRow.ColumnSpacing(6);
        for (int col = 0; col < 6; ++col)
        {
            AddColumn(colorRow, GridUnitType::Star, 1);
            auto const& c = kBackColors[row * 6 + col];
            ToggleButton btn;
            btn.HorizontalAlignment(HorizontalAlignment::Stretch);
            btn.MinHeight(30);
            btn.Padding(Thickness{ 4, 4, 4, 4 });
            btn.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
            ToolTipService::SetToolTip(btn, box_value(c.tip));
            Border swatch;
            swatch.Width(16);
            swatch.Height(16);
            swatch.CornerRadius(CornerRadius{ 8, 8, 8, 8 });
            swatch.Background(SolidColorBrush(winrt::Windows::UI::Color{ 0xFF, c.r, c.g, c.b }));
            btn.Content(swatch);
            int colorIdx = c.idx;
            btn.Click([this, applyBackLight, colorIdx](auto const&, auto const&) {
                if (m_syncingControls) return;
                int curMode = m_state.monitor.backLightMode;
                int targetMode = (curMode == 1 || curMode == 2) ? curMode : 1;
                applyBackLight(targetMode, colorIdx);
            });
            Grid::SetColumn(btn, col);
            colorRow.Children().Append(btn);
            m_backLightColorButtons.push_back({ colorIdx, btn });
        }
        m_backLightColorPanel.Children().Append(colorRow);
    }
    m_backLightPanel.Children().Append(m_backLightColorPanel);
    tab.Children().Append(m_backLightPanel);

    tab.Children().Append(label(L"信号源"));
    tab.Children().Append(BuildOptionRow(
        { { 29, L"DP" }, { 23, L"HDMI 1" }, { 24, L"HDMI 2" }, { 30, L"USB-C" } },
        m_sourceButtons,
        [this](int v) { m_send(TrayProtocol::Command::SwitchSource, v); }));

    tab.Children().Append(label(L"声音输出设备"));
    tab.Children().Append(BuildOptionRow(
        { { 0, L"扬声器" }, { 8, L"HDMI eARC" }, { 5, L"耳机孔" } },
        m_soundOutputButtons,
        [this](int v) { m_sendParam("sound_output", v); }));

    tab.Children().Append(label(L"虚拟遥控器"));
    Button openRemoteBtn;
    openRemoteBtn.Content(box_value(L"打开独立遥控器窗口（可拖动置顶）"));
    openRemoteBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
    openRemoteBtn.MinHeight(36);
    openRemoteBtn.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
    openRemoteBtn.Click([this](auto const&, auto const&) {
        HidePanel();
        if (OnOpenRemote) OnOpenRemote();
    });
    tab.Children().Append(openRemoteBtn);

    TextBlock remoteHint;
    remoteHint.Text(L"独立弹窗可自由拖动到屏幕任意位置，避免遮挡显示器右下角自带菜单；窗口聚焦时支持键盘方向键、回车与退格操作。");
    remoteHint.FontSize(11);
    remoteHint.TextWrapping(TextWrapping::Wrap);
    m_secondaryTexts.push_back(remoteHint);
    tab.Children().Append(remoteHint);

    return tab;
}

Grid MainWindow::BuildBacklightRow()
{
    Grid row;
    row.ColumnSpacing(10);
    AddColumn(row, GridUnitType::Auto, 0);
    AddColumn(row, GridUnitType::Star, 1);
    AddColumn(row, GridUnitType::Auto, 0);

    m_backlightIcon = FontIcon();
    m_backlightIcon.Glyph(L"\uE706");
    m_backlightIcon.FontSize(14);
    m_backlightIcon.Width(32);
    m_backlightIcon.VerticalAlignment(VerticalAlignment::Center);
    m_secondaryIcons.push_back(m_backlightIcon);
    row.Children().Append(m_backlightIcon);

    m_backlightSlider = Slider();
    m_backlightSlider.Minimum(1); m_backlightSlider.Maximum(100); m_backlightSlider.StepFrequency(1);
    m_backlightSlider.IsThumbToolTipEnabled(false); m_backlightSlider.MinHeight(32);
    m_backlightSlider.VerticalAlignment(VerticalAlignment::Center);
    Grid::SetColumn(m_backlightSlider, 1);
    row.Children().Append(m_backlightSlider);

    m_backlightValue = TextBlock();
    m_backlightValue.FontSize(12); m_backlightValue.TextAlignment(TextAlignment::Right);
    m_backlightValue.Width(28); m_backlightValue.VerticalAlignment(VerticalAlignment::Center);
    m_backlightValue.Text(L"0");
    m_secondaryTexts.push_back(m_backlightValue);
    Grid::SetColumn(m_backlightValue, 2);
    row.Children().Append(m_backlightValue);
    return row;
}

Grid MainWindow::BuildVolumeRow()
{
    Grid row;
    row.ColumnSpacing(10);
    AddColumn(row, GridUnitType::Auto, 0);
    AddColumn(row, GridUnitType::Star, 1);
    AddColumn(row, GridUnitType::Auto, 0);

    m_volumeIcon = FontIcon();
    m_volumeIcon.Glyph(L"\uE767");
    m_volumeIcon.FontSize(14);
    m_volumeIcon.VerticalAlignment(VerticalAlignment::Center);

    m_muteButton = Button();
    m_muteButton.Background(Ui::Brush(Ui::Rgba(0, 0, 0, 0)));
    m_muteButton.BorderThickness(Thickness{ 0, 0, 0, 0 });
    m_muteButton.Padding(Thickness{ 4, 4, 4, 4 });
    m_muteButton.Width(32); m_muteButton.MinHeight(28);
    m_muteButton.CornerRadius(CornerRadius{ 5, 5, 5, 5 });
    m_muteButton.Content(m_volumeIcon);
    m_muteButton.Click([this](auto const&, auto const&) { m_send(TrayProtocol::Command::ToggleMute, 0); });
    row.Children().Append(m_muteButton);

    m_volumeSlider = Slider();
    m_volumeSlider.Minimum(0); m_volumeSlider.Maximum(100); m_volumeSlider.StepFrequency(1);
    m_volumeSlider.IsThumbToolTipEnabled(false); m_volumeSlider.MinHeight(32);
    m_volumeSlider.VerticalAlignment(VerticalAlignment::Center);
    Grid::SetColumn(m_volumeSlider, 1);
    row.Children().Append(m_volumeSlider);

    m_volumeValue = TextBlock();
    m_volumeValue.FontSize(12); m_volumeValue.TextAlignment(TextAlignment::Right);
    m_volumeValue.Width(28); m_volumeValue.VerticalAlignment(VerticalAlignment::Center);
    m_volumeValue.Text(L"0");
    m_secondaryTexts.push_back(m_volumeValue);
    Grid::SetColumn(m_volumeValue, 2);
    row.Children().Append(m_volumeValue);
    return row;
}

void MainWindow::SelectTab(int index)
{
    m_activeTab = std::clamp(index, 0, static_cast<int>(m_tabPanels.size()) - 1);
    for (size_t i = 0; i < m_tabPanels.size(); ++i)
    {
        bool active = static_cast<int>(i) == m_activeTab;
        m_tabButtons[i].IsChecked(active);
        m_tabPanels[i].Visibility(active ? Visibility::Visible : Visibility::Collapsed);
    }
    if (m_scroll) m_scroll.ChangeView(nullptr, 0.0, nullptr, true);
    if (m_activeTab > 0 && m_state.online)
    {
        auto now = std::chrono::steady_clock::now();
        if (!m_state.monitor.fullStateLoaded || now - m_lastFullRefresh >= std::chrono::seconds(2))
        {
            m_lastFullRefresh = now;
            m_send(TrayProtocol::Command::RefreshFull, 0);
        }
    }
    ResizeToFitContent();
    if (m_appWindow && m_appWindow.IsVisible()) PositionPanel();
}

void MainWindow::CreateCommitTimers()
{
    auto dispatcher = DispatcherQueue::GetForCurrentThread();
    m_volumeCommitTimer = dispatcher.CreateTimer();
    m_volumeCommitTimer.Interval(std::chrono::milliseconds(250));
    m_volumeCommitTimer.IsRepeating(false);
    m_volumeCommitTimer.Tick([this](auto const&, auto const&) { m_volumeCommitTimer.Stop(); CommitVolume(); });

    m_backlightCommitTimer = dispatcher.CreateTimer();
    m_backlightCommitTimer.Interval(std::chrono::milliseconds(250));
    m_backlightCommitTimer.IsRepeating(false);
    m_backlightCommitTimer.Tick([this](auto const&, auto const&) { m_backlightCommitTimer.Stop(); CommitBacklight(); });

    m_paramDebounceTimer = dispatcher.CreateTimer();
    m_paramDebounceTimer.Interval(std::chrono::milliseconds(120));
    m_paramDebounceTimer.IsRepeating(false);
    m_paramDebounceTimer.Tick([this](auto const&, auto const&) { m_paramDebounceTimer.Stop(); FlushDebouncedSliders(); });
}

void MainWindow::ScheduleDebouncedParam(std::string const& key, int value)
{
    m_pendingParams[key] = value;
    if (m_paramDebounceTimer) { m_paramDebounceTimer.Stop(); m_paramDebounceTimer.Start(); }
    else FlushDebouncedSliders();
}

void MainWindow::ScheduleDebouncedRgbGains(int r, int g, int b)
{
    m_pendingRgbGains = std::array<int, 3>{ r, g, b };
    if (m_paramDebounceTimer) { m_paramDebounceTimer.Stop(); m_paramDebounceTimer.Start(); }
    else FlushDebouncedSliders();
}

void MainWindow::ScheduleDebouncedLight(int mode, int brightness, int colorTemp, int colorValue)
{
    m_pendingScreenLight = std::array<int, 4>{ mode, brightness, colorTemp, colorValue };
    if (m_paramDebounceTimer) { m_paramDebounceTimer.Stop(); m_paramDebounceTimer.Start(); }
    else FlushDebouncedSliders();
}

void MainWindow::FlushDebouncedSliders()
{
    if (!m_pendingParams.empty())
    {
        auto params = std::move(m_pendingParams);
        m_pendingParams.clear();
        for (auto const& [k, v] : params)
            m_sendParam(k, v);
    }
    if (m_pendingRgbGains)
    {
        auto rgb = *m_pendingRgbGains;
        m_pendingRgbGains.reset();
        if (OnSetColorGains) OnSetColorGains(rgb[0], rgb[1], rgb[2]);
    }
    if (m_pendingScreenLight)
    {
        auto lt = *m_pendingScreenLight;
        m_pendingScreenLight.reset();
        if (OnSetScreenLight) OnSetScreenLight(lt[0], lt[1], lt[2], lt[3]);
    }
}

void MainWindow::WireSliders()
{
    if (m_backlightSlider)
    {
        m_backlightSlider.ValueChanged([this](auto const&, RangeBaseValueChangedEventArgs const& args) {
            if (m_syncingBacklight) return;
            if (m_backlightValue) m_backlightValue.Text(hstring(FormatInt(args.NewValue())));
            if (!m_backlightDragging) StartCommit(false);
        });
        m_backlightSlider.Loaded([this](auto const&, auto const&) {
            if (m_backlightThumbWired) return;
            if (auto thumb = FindThumbInTree(m_backlightSlider))
            {
                m_backlightThumbWired = true;
                thumb.DragStarted([this](auto const&, auto const&) {
                    m_backlightDragging = true; StopCommit(false);
                    m_send(TrayProtocol::Command::BeginBacklightDrag, 0);
                });
                thumb.DragCompleted([this](auto const&, auto const&) {
                    m_backlightDragging = false; CommitBacklight();
                });
            }
        });
    }
    if (m_volumeSlider)
    {
        m_volumeSlider.ValueChanged([this](auto const&, RangeBaseValueChangedEventArgs const& args) {
            if (m_syncingVolume) return;
            if (m_volumeValue) m_volumeValue.Text(hstring(FormatInt(args.NewValue())));
            if (!m_volumeDragging) StartCommit(true);
        });
        m_volumeSlider.Loaded([this](auto const&, auto const&) {
            if (m_volumeThumbWired) return;
            if (auto thumb = FindThumbInTree(m_volumeSlider))
            {
                m_volumeThumbWired = true;
                thumb.DragStarted([this](auto const&, auto const&) {
                    m_volumeDragging = true; StopCommit(true);
                    m_send(TrayProtocol::Command::BeginVolumeDrag, 0);
                });
                thumb.DragCompleted([this](auto const&, auto const&) {
                    m_volumeDragging = false; CommitVolume();
                });
            }
        });
    }
}

void MainWindow::ApplyPalette()
{
    if (!m_root) return;
    m_root.Background(Ui::Brush(Ui::Rgba(0, 0, 0, 0)));
    m_panelRoot.Background(nullptr);
    m_footerSurface.Background(Application::Current().Resources().Lookup(box_value(L"SubtleFillColorSecondaryBrush")).as<Brush>());

    for (auto const& d : m_dividers) d.Fill(Ui::Brush(m_palette.Divider));
    for (auto const& t : m_secondaryTexts) t.Foreground(Ui::Brush(m_palette.SecondaryText));
    for (auto const& t : m_primaryTexts) t.Foreground(Ui::Brush(m_palette.PrimaryText));
    for (auto const& ic : m_secondaryIcons) ic.Foreground(Ui::Brush(m_palette.SecondaryText));
    UpdateStatusRow();
}

void MainWindow::ApplyState(std::string const& presetsJson)
{
    if (!presetsJson.empty() && presetsJson != m_lastPresetsJson)
    {
        m_lastPresetsJson = presetsJson;
        m_presetStore.LoadFromJson(presetsJson);
        RebuildPresetCards();
    }

    m_syncingControls = true;
    UpdateStatusRow();
    UpdateQuickControls();
    UpdatePictureControls();
    UpdateGameControls();
    UpdateLightControls();
    SyncSliders();
    UpdateVolumeGlyph();
    m_syncingControls = false;

    ResizeToFitContent();
    if (m_appWindow && m_appWindow.IsVisible()) PositionPanel();
}

void MainWindow::UpdateStatusRow()
{
    if (!m_statusText) return;
    if (m_updateBanner && m_updateBannerText)
    {
        if (m_state.updateBannerVisible && m_state.latestVersion[0] != L'\0')
        {
            m_updateBanner.Background(Ui::Brush(m_palette.AccentFill));
            m_updateBannerText.Foreground(Ui::Brush(m_palette.PrimaryText));
            m_updateBannerText.Text(hstring(L"发现新版本 v" + std::wstring(m_state.latestVersion)));
            m_updateBanner.Visibility(Visibility::Visible);
        }
        else
        {
            m_updateBanner.Visibility(Visibility::Collapsed);
        }
    }
    bool isHdr = m_state.monitor.EffectiveHdr();
    m_hdrBadgeText.Text(isHdr ? L"HDR" : L"SDR");
    m_hdrBadge.Background(Ui::Brush(isHdr ? m_palette.Accent : m_palette.AccentFill));
    m_hdrBadgeText.Foreground(Ui::Brush(isHdr ? Ui::Rgb(255, 255, 255) : m_palette.Accent));

    auto signalSummary = [&]() -> std::wstring {
        std::wstring s = GPro::SourceNameW(m_state.monitor.source);
        if (m_state.displayWidth > 0 && m_state.displayHeight > 0)
        {
            s.append(L" · ")
             .append(std::to_wstring(m_state.displayWidth))
             .append(L"×")
             .append(std::to_wstring(m_state.displayHeight));
            if (m_state.displayRefreshHz > 0)
                s.append(L" ").append(std::to_wstring(m_state.displayRefreshHz)).append(L"Hz");
        }
        return s;
    };

    if (m_state.lan)
    {
        if (!m_state.configured)
        {
            m_statusText.Text(L"局域网未配置，请点击去设置");
            m_statusText.Foreground(Ui::Brush(m_palette.Offline));
            m_statusDot.Fill(Ui::Brush(m_palette.Unknown));
            m_configureButton.Visibility(Visibility::Visible);
        }
        else
        {
            std::wstring text = Ble::Detail(m_state.bleStatus, m_state.bleError, m_state.bleCommand, true);
            if (m_state.online && m_state.bleError == Ble::Error::None)
                text = std::wstring(L"局域网已连接 · ") + signalSummary();
            m_statusText.Text(hstring(text));
            m_statusText.Foreground(Ui::Brush(m_state.online ? m_palette.PrimaryText : m_palette.Offline));
            m_statusDot.Fill(Ui::Brush(m_state.online ? m_palette.Online : m_palette.Offline));
            m_configureButton.Visibility(m_state.online ? Visibility::Collapsed : Visibility::Visible);
        }
    }
    else if (m_state.bluetooth)
    {
        auto text = Ble::Detail(m_state.bleStatus, m_state.bleError, m_state.bleCommand);
        if (m_state.online && m_state.bleError == Ble::Error::None)
            text.append(L" · ").append(signalSummary());
        m_statusText.Text(hstring(text));
        m_statusText.Foreground(Ui::Brush(m_state.online ? m_palette.PrimaryText : m_palette.Offline));
        m_statusDot.Fill(Ui::Brush(m_state.online ? m_palette.Online : m_palette.Offline));
        m_configureButton.Visibility(Visibility::Collapsed);
    }
    else if (m_state.adbMissing)
    {
        m_statusText.Text(L"未找到 adb，请安装 platform-tools");
        m_statusDot.Fill(Ui::Brush(m_palette.Unknown));
        m_configureButton.Visibility(Visibility::Collapsed);
    }
    else if (!m_state.configured)
    {
        m_statusText.Text(L"未配置设备");
        m_statusDot.Fill(Ui::Brush(m_palette.Unknown));
        m_configureButton.Visibility(Visibility::Visible);
    }
    else
    {
        std::wstring text = m_state.online
            ? (std::wstring(L"ADB 已连接 · ") + signalSummary())
            : std::wstring(L"ADB 未连接");
        m_statusText.Text(hstring(text));
        m_statusText.Foreground(Ui::Brush(m_state.online ? m_palette.PrimaryText : m_palette.Offline));
        m_statusDot.Fill(Ui::Brush(m_state.online ? m_palette.Online : m_palette.Offline));
        m_configureButton.Visibility(Visibility::Collapsed);
    }
}

void MainWindow::UpdateQuickControls()
{
    bool online = m_state.online;
    std::string activeId(m_state.activePresetId, strnlen(m_state.activePresetId, sizeof(m_state.activePresetId)));
    for (auto const& card : m_presetCards)
    {
        card.button.IsChecked(card.id == activeId);
        card.button.IsEnabled(online);
    }
    if (m_restoreBaselineBtn)
        m_restoreBaselineBtn.Visibility(!activeId.empty() && m_presetStore.Baseline() ? Visibility::Visible : Visibility::Collapsed);

    if (m_backlightSlider) m_backlightSlider.IsEnabled(online);
    if (m_volumeSlider) m_volumeSlider.IsEnabled(online);
    if (m_muteButton) m_muteButton.IsEnabled(online);
}

void MainWindow::UpdatePictureControls()
{
    auto const& m = m_state.monitor;
    bool online = m_state.online;
    int sceneId = m.pictureScenario >= 0 ? m.pictureScenario : m.pictureMode;
    if (m_sceneLabel)
        m_sceneLabel.Text(std::wstring(GPro::PictureSceneNameW(sceneId)) + L" (#" + std::to_wstring(sceneId) + L")");

    auto primary = GPro::PrimaryPictureMode(m.pictureMode).value_or(-1);
    for (auto const& b : m_picModeButtons) { b.button.IsChecked(b.value == primary); b.button.IsEnabled(online); }
    for (auto const& b : m_picLdButtons) { b.button.IsChecked(b.value == m.localDimming); b.button.IsEnabled(online); }

    m_colorTempCombo.SelectedIndex(IndexOfValue(kColorTempValues, m.colorTemp));
    m_colorTempCombo.IsEnabled(online);
    m_rgbGainsSection.Visibility(m.colorTemp == 3 ? Visibility::Visible : Visibility::Collapsed);
    m_redGainSlider.Value(m.redGain);
    m_greenGainSlider.Value(m.greenGain);
    m_blueGainSlider.Value(m.blueGain);

    m_gamutCombo.SelectedIndex(IndexOfValue(kGamutValues, m.gamut));       m_gamutCombo.IsEnabled(online);
    m_responseCombo.SelectedIndex(IndexOfValue(kResponseValues, m.responseTime)); m_responseCombo.IsEnabled(online);
    m_memcCombo.SelectedIndex(IndexOfValue(kMemcValues, m.memc));          m_memcCombo.IsEnabled(online);

    bool isHdr = m.EffectiveHdr();
    m_hdrToneSection.Visibility(isHdr ? Visibility::Visible : Visibility::Collapsed);
    m_hdrToneCombo.SelectedIndex(IndexOfValue(kHdrToneValues, m.hdrToneMapping)); m_hdrToneCombo.IsEnabled(online);

    m_lightSensorSwitch.IsOn(m.lightSensor == 1); m_lightSensorSwitch.IsEnabled(online);
    m_dynDefSwitch.Visibility(m_state.hasDynamicDefinition ? Visibility::Visible : Visibility::Collapsed);
    m_dynDefSwitch.IsOn(m.dynamicDefinition == 1); m_dynDefSwitch.IsEnabled(online);

    auto setFine = [&](std::string const& k, int v) {
        for (auto& s : m_fineSliders)
        {
            if (s.key == k) { s.slider.Value(v); s.valueText.Text(std::to_wstring(v)); s.slider.IsEnabled(online); }
        }
    };
    setFine("black_level", m.blackLevel);
    setFine("contrast", m.contrast);
    setFine("saturation", m.saturation);
    setFine("hue", m.hue);
    setFine("sharpness", m.sharpness);
}

void MainWindow::UpdateGameControls()
{
    auto const& m = m_state.monitor;
    bool online = m_state.online;
    m_mode320Switch.IsOn(m.mode320 == 1);          m_mode320Switch.IsEnabled(online);
    m_freesyncSwitch.IsOn(m.freesync == 1);        m_freesyncSwitch.IsEnabled(online);
    m_crosshairCombo.SelectedIndex(IndexOfValue(kCrosshairValues, m.crosshair)); m_crosshairCombo.IsEnabled(online);
    m_dynCrosshairSwitch.IsOn(m.dynamicCrosshair == 1); m_dynCrosshairSwitch.IsEnabled(online);
    m_sniperCombo.SelectedIndex(IndexOfValue(kSniperValues, m.sniperScope));     m_sniperCombo.IsEnabled(online);
    m_sniperNightSwitch.IsOn(m.sniperNight == 1);  m_sniperNightSwitch.IsEnabled(online);
    if (m_state.fpsBinaryOnly)
    {
        m_fpsCombo.Visibility(Visibility::Collapsed);
        m_fpsBinarySwitch.Visibility(Visibility::Visible);
        m_fpsBinarySwitch.IsOn(m.fpsCounterLegacy == 1);
        m_fpsBinarySwitch.IsEnabled(online);
    }
    else
    {
        m_fpsCombo.Visibility(Visibility::Visible);
        m_fpsBinarySwitch.Visibility(Visibility::Collapsed);
        m_fpsCombo.SelectedIndex(IndexOfValue(kFpsValues, m.fpsCounter));
        m_fpsCombo.IsEnabled(online);
    }
    m_stopwatchSwitch.Visibility(m_state.hasStopwatch ? Visibility::Visible : Visibility::Collapsed);
    m_stopwatchSwitch.IsOn(m.stopwatch == 1);      m_stopwatchSwitch.IsEnabled(online);
    m_timerCombo.Visibility(m_state.hasGameTimer ? Visibility::Visible : Visibility::Collapsed);
    m_timerCombo.SelectedIndex(IndexOfValue(kTimerValues, m.gameTimer));         m_timerCombo.IsEnabled(online);
    if (m_blackStretchCombo)
    {
        m_blackStretchCombo.Visibility(m_state.hasBlackStretch ? Visibility::Visible : Visibility::Collapsed);
        m_blackStretchCombo.SelectedIndex(IndexOfValue(kBlackStretchValues, m.blackStretch));
        m_blackStretchCombo.IsEnabled(online);
    }
}

void MainWindow::UpdateLightControls()
{
    auto const& m = m_state.monitor;
    bool online = m_state.online;
    if (m_screenLightPanel)
        m_screenLightPanel.Visibility(m_state.hasBackRgbLight ? Visibility::Collapsed : Visibility::Visible);
    if (m_lightBrightRow)
        m_lightBrightRow.Visibility((m.lightMode == 0 || m.lightMode == 2) ? Visibility::Visible : Visibility::Collapsed);
    if (m_lightTempPanel)
        m_lightTempPanel.Visibility(m.lightMode == 0 ? Visibility::Visible : Visibility::Collapsed);
    if (m_lightColorPanel)
        m_lightColorPanel.Visibility(m.lightMode == 2 ? Visibility::Visible : Visibility::Collapsed);
    if (m_backLightPanel)
        m_backLightPanel.Visibility(m_state.hasBackRgbLight ? Visibility::Visible : Visibility::Collapsed);
    if (m_backLightColorPanel)
        m_backLightColorPanel.Visibility((m.backLightMode == 1 || m.backLightMode == 2) ? Visibility::Visible : Visibility::Collapsed);

    for (auto const& b : m_lightModeButtons) { b.button.IsChecked(b.value == m.lightMode); b.button.IsEnabled(online); }
    for (auto const& b : m_lightTempButtons) { b.button.IsChecked(b.value == m.lightTemp); b.button.IsEnabled(online); }
    for (auto const& b : m_lightColorButtons) { b.button.IsChecked(b.value == m.lightColor); b.button.IsEnabled(online); }
    for (auto const& b : m_backLightModeButtons) { b.button.IsChecked(b.value == m.backLightMode); b.button.IsEnabled(online); }
    for (auto const& b : m_backLightColorButtons) { b.button.IsChecked(b.value == m.backLightColor); b.button.IsEnabled(online); }
    for (auto const& b : m_sourceButtons)
    {
        b.button.Visibility((b.value == 30 && !m_state.hasUsbC) ? Visibility::Collapsed : Visibility::Visible);
        b.button.IsChecked(b.value == m.source);
        b.button.IsEnabled(online);
    }
    for (auto const& b : m_soundOutputButtons)
    {
        b.button.Visibility((b.value == 8 && !m_state.hasEarc) ? Visibility::Collapsed : Visibility::Visible);
        b.button.IsChecked(b.value == m.soundOutput);
        b.button.IsEnabled(online);
    }
    m_lightBrightSlider.Value(m.lightBrightness + 1);
    m_lightBrightSlider.IsEnabled(online);
    m_lightBrightValue.Text(std::to_wstring(m.lightBrightness + 1));
}

void MainWindow::UpdateVolumeGlyph()
{
    if (!m_volumeIcon) return;
    m_volumeIcon.Glyph(m_state.monitor.muted || m_state.monitor.volume <= 0 ? L"\uE74F" : L"\uE767");
}

void MainWindow::SyncSliders()
{
    if (m_backlightSlider)
    {
        if (!m_backlightDragging)
        {
            m_syncingBacklight = true;
            m_backlightSlider.Value(std::max(1, m_state.monitor.backlight));
            m_syncingBacklight = false;
        }
        if (m_backlightValue) m_backlightValue.Text(hstring(FormatInt(m_backlightSlider.Value())));
    }
    if (m_volumeSlider)
    {
        if (!m_volumeDragging)
        {
            m_syncingVolume = true;
            double mx = std::max(1, m_state.monitor.volumeMax);
            if (std::abs(m_volumeSlider.Maximum() - mx) > 0.5) m_volumeSlider.Maximum(mx);
            m_volumeSlider.Value(m_state.monitor.volume);
            m_syncingVolume = false;
        }
        if (m_volumeValue) m_volumeValue.Text(hstring(FormatInt(m_volumeSlider.Value())));
    }
}

void MainWindow::OpenSettings(bool presetsTab)
{
    HidePanel();
    if (OnOpenSettings) OnOpenSettings(presetsTab);
}

void MainWindow::StartCommit(bool volume)
{
    auto& t = volume ? m_volumeCommitTimer : m_backlightCommitTimer;
    if (t) { t.Stop(); t.Start(); }
}
void MainWindow::StopCommit(bool volume)
{
    auto& t = volume ? m_volumeCommitTimer : m_backlightCommitTimer;
    if (t) t.Stop();
}
void MainWindow::CommitVolume()
{
    if (!m_volumeSlider || m_syncingVolume) return;
    m_send(TrayProtocol::Command::SetVolume, static_cast<int>(std::lround(m_volumeSlider.Value())));
}
void MainWindow::CommitBacklight()
{
    if (!m_backlightSlider || m_syncingBacklight) return;
    m_send(TrayProtocol::Command::SetBacklight, static_cast<int>(std::lround(m_backlightSlider.Value())));
}

double MainWindow::ScaleFactor() const
{
    UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
    if (dpi != 0) return static_cast<double>(dpi) / 96.0;
    if (m_root && m_root.XamlRoot())
    {
        double s = m_root.XamlRoot().RasterizationScale();
        if (s > 0.0) return s;
    }
    return 1.0;
}

void MainWindow::ResizeToFitContent()
{
    if (!m_panelRoot || !m_appWindow || m_resizing) return;
    m_resizing = true;
    struct Reset { bool& f; ~Reset() { f = false; } } r{ m_resizing };

    double scale = ScaleFactor();
    double maxPanelH = 680.0;
    if (m_panelAnchor)
    {
        double workH = static_cast<double>(m_panelAnchor->workArea.bottom - m_panelAnchor->workArea.top) / scale;
        if (workH > 100.0)
            maxPanelH = std::clamp(std::floor(workH - 24.0), 260.0, 680.0);
    }
    else if (m_hwnd)
    {
        MONITORINFO info{ sizeof(info) };
        if (GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &info))
        {
            double workH = static_cast<double>(info.rcWork.bottom - info.rcWork.top) / scale;
            if (workH > 100.0)
                maxPanelH = std::clamp(std::floor(workH - 24.0), 260.0, 680.0);
        }
    }

    float width = static_cast<float>(m_panelWidthDip);
    float inf = std::numeric_limits<float>::infinity();
    double height = 220.0;

    if (m_topArea && m_scroll && m_footerWrap && m_activeTab >= 0 && m_activeTab < static_cast<int>(m_tabPanels.size()))
    {
        m_topArea.Measure({ width, inf });
        m_footerWrap.Measure({ width, inf });

        auto activePanel = m_tabPanels[static_cast<size_t>(m_activeTab)];
        activePanel.InvalidateMeasure();
        float innerWidth = std::max(100.0f, width - 40.0f); // m_contentHost Padding: 20 left + 20 right
        activePanel.Measure({ innerWidth, inf });

        double topH = std::ceil(static_cast<double>(m_topArea.DesiredSize().Height));
        double footerH = std::ceil(static_cast<double>(m_footerWrap.DesiredSize().Height));
        double contentH = std::ceil(static_cast<double>(activePanel.DesiredSize().Height)) + 18.0; // 2 top + 16 bottom
        double maxScrollH = std::max(80.0, std::min(520.0, maxPanelH - topH - footerH));
        double scrollH = std::clamp(contentH, 80.0, maxScrollH);

        m_scroll.MaxHeight(maxScrollH);
        m_scroll.Height(scrollH);
        m_scroll.InvalidateMeasure();
        height = std::clamp(std::ceil(topH + scrollH + footerH), 220.0, maxPanelH);
    }
    else
    {
        m_panelRoot.Measure({ width, inf });
        height = std::clamp(std::ceil(static_cast<double>(m_panelRoot.DesiredSize().Height)), 220.0, maxPanelH);
    }

    int w = static_cast<int>(std::ceil(m_panelWidthDip * scale));
    int h = static_cast<int>(std::ceil(height * scale));
    m_appWindow.Resize({ w, h });
    ApplyRoundedRegion(w, h, scale);
}

void MainWindow::ApplyRoundedRegion(int width, int height, double scale)
{
    if (m_dwmCorners || !m_hwnd) return;
    int radius = static_cast<int>(std::lround(12.0 * scale));
    HRGN rgn = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius, radius);
    if (rgn) SetWindowRgn(m_hwnd, rgn, TRUE);
}

void MainWindow::CapturePanelAnchor()
{
    RECT trayRect{};
    HMONITOR monitor = nullptr;
    if (m_trayRectProvider && m_trayRectProvider(trayRect))
    {
        POINT center{ (trayRect.left + trayRect.right) / 2, (trayRect.top + trayRect.bottom) / 2 };
        monitor = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
    }
    if (!monitor)
    {
        POINT cursor{}; GetCursorPos(&cursor);
        monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    }
    MONITORINFO info{ sizeof(info) };
    if (GetMonitorInfoW(monitor, &info))
    {
        PanelPlacement::Rect mon{ info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom };
        PanelPlacement::Rect work{ info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom };
        m_panelAnchor = PanelPlacement::FromMonitor(mon, work);
    }
}

void MainWindow::PositionPanel()
{
    if (!m_appWindow) return;
    if (!m_panelAnchor) CapturePanelAnchor();
    if (!m_panelAnchor) return;
    auto size = m_appWindow.Size();
    int margin = static_cast<int>(std::lround(12.0 * ScaleFactor()));
    auto pos = PanelPlacement::Place(*m_panelAnchor, size.Width, size.Height, margin);
    m_appWindow.Move({ pos.x, pos.y });
}

void MainWindow::ScheduleDisplayRelayout()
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

void MainWindow::RelayoutForDisplayChange()
{
    if (!m_appWindow || !m_hwnd) return;
    m_panelAnchor.reset();
    if (!IsVisible()) return;
    CapturePanelAnchor();
    ResizeToFitContent();
    PositionPanel();
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (m_root) m_root.UpdateLayout();
}

void MainWindow::TogglePanel()
{
    auto now = std::chrono::steady_clock::now();
    if (IsVisible()) { HidePanel(); return; }
    if (now - m_lastHidden < std::chrono::milliseconds(180)) return;
    ShowPanel();
}

void MainWindow::ShowPanel()
{
    if (!m_appWindow) return;
    double scaleBefore = ScaleFactor();
    CapturePanelAnchor();
    ResizeToFitContent();
    PositionPanel();
    m_appWindow.Show();
    m_window.Activate();
    SetForegroundWindow(m_hwnd);
    if (std::abs(ScaleFactor() - scaleBefore) > 0.001)
        ScheduleDisplayRelayout();
    m_send(TrayProtocol::Command::Refresh, 0);
}

void MainWindow::HidePanel()
{
    if (m_paramDebounceTimer) m_paramDebounceTimer.Stop();
    FlushDebouncedSliders();
    if (!m_appWindow || !m_appWindow.IsVisible()) return;
    m_lastHidden = std::chrono::steady_clock::now();
    m_appWindow.Hide();
}

bool MainWindow::IsVisible() const
{
    return m_appWindow && m_appWindow.IsVisible();
}
