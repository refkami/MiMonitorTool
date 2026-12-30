#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>

#include "HdrMonitor.h"
#include "Microphone.h"
#include "PresetEngine.h"
#include "TrayProtocol.h"

class SettingsWindow
{
public:
    SettingsWindow();
    ~SettingsWindow();

    SettingsWindow(SettingsWindow const&) = delete;
    SettingsWindow& operator=(SettingsWindow const&) = delete;

    void Show(int initialTab = 0);
    void Hide();
    bool IsVisible() const { return m_appWindow && m_appWindow.IsVisible(); }
    void ApplyState(
        TrayProtocol::Snapshot const& state,
        std::string const& presetsJson,
        std::string const& scanResultsJson);

    std::function<void()> OnSaved;
    std::function<void()> OnReloadSettings;
    std::function<bool(int)> OnCaptureChanged;
    std::function<void()> OnStartLanScan;
    std::function<void()> OnStartLanDiscovery;
    std::function<void(std::string const&)> OnInstallCompanion;
    std::function<void(std::string const&)> OnApplyPreset;
    std::function<void(std::string const&)> OnSavePresetsJson;
    std::function<void(std::string const&)> OnCapturePreset;
    std::function<void(std::string const&)> OnUpdatePresetSlot;
    std::function<void()> OnInstallUpdate;
    std::function<void()> OnCheckForUpdates;

private:
    void BuildUi();
    winrt::Microsoft::UI::Xaml::Controls::StackPanel BuildConnectionTab();
    winrt::Microsoft::UI::Xaml::Controls::StackPanel BuildPresetsTab();
    winrt::Microsoft::UI::Xaml::Controls::StackPanel BuildSystemTab();
    void SelectTab(int index);
    void ApplyTheme();
    void ClearError();
    void ChangeMode();
    void UpdateMicTimer();
    void SaveConnection(bool close = true);
    void SyncSystemSwitches();
    void RebuildPresetList();
    void LoadPresetIntoEditor(std::string const& id);
    void SaveEditorToPreset();
    void LoadSlotFieldsToEditor(bool hdrSlot);
    void SaveSlotFieldsFromEditor(bool hdrSlot);
    void UpdatePresetSectionVisibility();
    void RebuildScanResults(std::string const& json);
    void RefreshDisplaysList();
    void ResizeToContent();
    void CenterOnScreen();
    void EnsureOnScreen();
    void ScheduleDisplayRelayout();
    void RelayoutForDisplayChange();
    static LRESULT CALLBACK FrameSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR refData);

    winrt::Microsoft::UI::Xaml::Window m_window{ nullptr };
    winrt::Microsoft::UI::Windowing::AppWindow m_appWindow{ nullptr };
    HWND m_hwnd{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Grid m_root{ nullptr };
    bool m_xamlRootHooked{ false };
    bool m_relayoutPending{ false };
    double m_lastScale{ 0.0 };

    int m_activeTab{ 0 };
    std::vector<winrt::Microsoft::UI::Xaml::Controls::Primitives::ToggleButton> m_tabButtons;
    std::vector<winrt::Microsoft::UI::Xaml::Controls::StackPanel> m_tabPanels;

    // Connection Tab
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_mode{ nullptr };
    MonitorMic::Probe m_probe;
    winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer m_micTimer{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_lanSection{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBox m_lanAddressField{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Button m_discoverLanBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_lanScanResultsPanel{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_companionTokenSection{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_adbSection{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_bleSection{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border m_installCard{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBox m_installIpField{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Button m_installScanBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Button m_installCompanionBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_installStatusText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_installScanResultsPanel{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBox m_addressField{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Button m_scanBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_scanResultsPanel{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::PasswordBox m_tokenField{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_bleDetail{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::InfoBar m_errorInfo{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Button m_saveConnBtn{ nullptr };
    std::wstring m_lastInstallStatus;

    // Presets Tab
    GPro::PresetStore m_store;
    std::string m_lastPresetsJson;
    std::string m_lastScanJson;
    std::string m_selectedPresetId;
    bool m_editingHdrSlot{ false };
    bool m_syncingEditor{ false };
    TrayProtocol::Snapshot m_lastSnapshot{};

    winrt::Microsoft::UI::Xaml::Controls::ListView m_presetList{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBox m_presetNameBox{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::CheckBox m_showQuickCheck{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_hkModCombo{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_hkKeyCombo{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edSystemHdr{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::CheckBox m_optPicture{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::CheckBox m_optSync{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::CheckBox m_optGame{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::CheckBox m_optLight{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::CheckBox m_optAudio{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::CheckBox m_optSource{ nullptr };

    // Dynamic parameter group sections (shown only when corresponding CheckBox is checked)
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_emptyOptHint{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border m_secPicture{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border m_secSync{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border m_secGame{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border m_secLight{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border m_secAudio{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border m_secSource{ nullptr };

    // Display Sync (320Hz / FreeSync)
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edMode320{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edFreesync{ nullptr };

    // Picture Slot (SDR / HDR)
    winrt::Microsoft::UI::Xaml::Controls::Primitives::ToggleButton m_slotSdrBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Primitives::ToggleButton m_slotHdrBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edPicMode{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edBacklight{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edBacklightText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edLocalDimming{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edColorTemp{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_edRgbSection{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edRedGain{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edGreenGain{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edBlueGain{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edGamut{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edResponse{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edMemc{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edHdrTone{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edLightSensor{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edDynDef{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edBlackLevel{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edBlackLevelText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edContrast{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edContrastText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edSaturation{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edSaturationText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edHue{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edHueText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edSharpness{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edSharpnessText{ nullptr };

    // Game Tools
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edCrosshair{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edDynCrosshair{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edSniperScope{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edSniperNight{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edFpsCounter{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edGameTimer{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edStopwatch{ nullptr };

    // Screen Light
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edLightMode{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edLightBright{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edLightBrightText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edLightTemp{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edLightColor{ nullptr };

    // Audio & Source
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edSoundOutput{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider m_edVolume{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_edVolumeText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_edMuted{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_edSource{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::InfoBar m_presetInfo{ nullptr };

    // System Tab
    std::vector<HdrMonitor::DisplayInfo> m_displays;
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_monitorModelCombo{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_detectedModelText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_hdrDisplayCombo{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_hdrAutoPresetSwitch{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ComboBox m_volumeKeyModeCombo{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_startupSwitch{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch m_autoUpdateSwitch{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_versionText{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Button m_checkUpdateBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Button m_downloadUpdateBtn{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock m_updateStatusText{ nullptr };
    bool m_syncingSystem{ false };
};
