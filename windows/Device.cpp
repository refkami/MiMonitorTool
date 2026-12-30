#include "pch.h"

#include "Device.h"
#include "Adb.h"
#include "Config.h"
#include "PresetEngine.h"
#include "Util.h"

#include <regex>
#include <sstream>
#include <wincrypt.h>

namespace
{
    constexpr wchar_t kCacheDir[] = L"/data/data/mitv.service/cache";
    constexpr wchar_t kMtkJarPath[] = L"/data/data/mitv.service/cache/MtkDirectTool.jar";
    constexpr wchar_t kVolJarPath[] = L"/data/data/mitv.service/cache/VolDirectTool.jar";
    constexpr wchar_t kLedJarPath[] = L"/data/data/mitv.service/cache/ColorfulLedTool.jar";
    constexpr wchar_t kJniResultFile[] = L"/data/data/mitv.service/cache/.jni_result";
    constexpr wchar_t kResultDir[] = L"/sdcard/Download/Mimonitor_Toolbox";
    constexpr wchar_t kBatchResultFile[] = L"/sdcard/Download/Mimonitor_Toolbox/.mtk_batch_result.txt";
    constexpr wchar_t kSetDoneFile[] = L"/sdcard/Download/Mimonitor_Toolbox/.mtk_set_done.txt";
    constexpr wchar_t kProcessPath[] = L"/system/bin/app_process";

    std::wstring FindAsset(std::wstring const& name)
    {
        auto exeDirectory = Util::ExeDirectory();
        auto direct = Util::JoinPath(exeDirectory, name);
        if (Util::FileExists(direct)) return direct;
        auto nested = Util::JoinPath(Util::JoinPath(exeDirectory, L"Assets"), name);
        if (Util::FileExists(nested)) return nested;
        return {};
    }

    bool DeployJarFile(std::wstring const& jarName, std::wstring const& remotePath)
    {
        auto local = FindAsset(jarName);
        if (local.empty()) return false;
        std::wstring staged = std::wstring(L"/sdcard/") + jarName;
        if (!Adb::Push(local, staged)) return false;
        auto copied = Adb::TvServiceRunChained({
            { L"cp", staged, remotePath },
            { L"chmod", L"644", remotePath },
        }, 6000);
        if (!copied) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        return true;
    }

    bool RunMtkSync(std::vector<std::wstring> const& mtkArgs, bool refreshPq, int timeoutMs = 6000)
    {
        std::vector<std::wstring> appProc = {
            std::wstring(L"CLASSPATH=") + kMtkJarPath,
            kProcessPath, kCacheDir, L"MtkDirectTool",
        };
        appProc.insert(appProc.end(), mtkArgs.begin(), mtkArgs.end());

        std::vector<std::vector<std::wstring>> chain;
        chain.push_back({ L"rm", L"-f", kJniResultFile, kSetDoneFile });
        chain.push_back(std::move(appProc));
        if (refreshPq)
        {
            chain.push_back({
                L"am", L"broadcast", L"-a", L"com.xiaomi.mitv.action.PIC_MODE_CHANGED",
                L"--ei", L"picmode", L"7",
            });
        }
        chain.push_back({ L"cp", kJniResultFile, kSetDoneFile });

        std::wstring tvCmd = Adb::BuildTvServiceCommand(chain);
        std::wstring shellCmd =
            std::wstring(L"mkdir -p ") + kResultDir + L"; rm -f " + kSetDoneFile + L"; " +
            tvCmd + L" >/dev/null; " +
            L"i=0; while [ $i -lt 25 ] && [ ! -f " + kSetDoneFile + L" ]; do sleep 0.1; i=$((i+1)); done; " +
            L"cat " + kSetDoneFile + L" 2>/dev/null";

        auto raw = Adb::Shell(shellCmd, timeoutMs);
        if (!raw) return false;
        auto trimmed = Util::Trim(*raw);
        if (trimmed.empty()) return false;
        if (trimmed.rfind(L"ERROR", 0) == 0 || trimmed.rfind(L"FATAL", 0) == 0) return false;
        return true;
    }

    bool PutGlobal(std::wstring const& key, int value)
    {
        return Adb::Shell(L"settings put global " + key + L" " + std::to_wstring(value)).has_value();
    }

    std::optional<int> GetGlobalInt(std::wstring const& key)
    {
        auto raw = Adb::Shell(L"settings get global " + key);
        if (!raw) return std::nullopt;
        return Util::ParseInt(*raw);
    }

    std::map<std::string, int> ReadGlobalBatch(std::vector<std::string> const& keys)
    {
        std::map<std::string, int> out;
        std::wstring script;
        for (auto const& k : keys)
        {
            auto wk = Config::Utf8ToWide(k);
            script += L"echo \"" + wk + L"=$(settings get global " + wk + L")\";";
        }
        auto raw = Adb::Shell(script, 8000);
        if (!raw) return out;
        std::wistringstream iss(*raw);
        std::wstring line;
        while (std::getline(iss, line))
        {
            auto eq = line.find(L'=');
            if (eq == std::wstring::npos || eq == 0) continue;
            auto k = Config::WideToUtf8(Util::Trim(line.substr(0, eq)));
            auto v = Util::ParseInt(line.substr(eq + 1));
            if (v) out[k] = *v;
        }
        return out;
    }

    std::optional<std::pair<int, int>> ParseVolume(std::wstring const& output)
    {
        static const std::wregex pattern(L"volume is (\\d+) in range \\[0\\.\\.(\\d+)\\]");
        std::wsmatch match;
        if (!std::regex_search(output, match, pattern)) return std::nullopt;
        return std::make_pair(std::stoi(match[1].str()), std::stoi(match[2].str()));
    }
}

bool Mtk::DeployAllJars()
{
    bool a = DeployJarFile(L"MtkDirectTool.jar", kMtkJarPath);
    bool b = DeployJarFile(L"VolDirectTool.jar", kVolJarPath);
    bool c = DeployJarFile(L"ColorfulLedTool.jar", kLedJarPath);
    return a && b && c;
}

bool Mtk::JniSet(std::wstring const& key, int value, int updateFlag)
{
    return RunMtkSync({ L"set", key, std::to_wstring(value), std::to_wstring(updateFlag) }, false);
}

std::map<std::string, int> Mtk::BatchGetJni(std::vector<std::wstring> const& keys)
{
    std::map<std::string, int> out;
    if (keys.empty()) return out;
    std::vector<std::wstring> parts = {
        std::wstring(L"CLASSPATH=") + kMtkJarPath,
        kProcessPath, kCacheDir,
        L"MtkDirectTool", L"batchGet",
    };
    parts.insert(parts.end(), keys.begin(), keys.end());
    std::wstring tvCmd = Adb::BuildTvServiceCommand({ parts });
    std::wstring shellCmd =
        std::wstring(L"mkdir -p ") + kResultDir + L"; rm -f " + kBatchResultFile + L"; " +
        tvCmd + L" >/dev/null; " +
        L"i=0; while [ $i -lt 30 ] && [ ! -f " + kBatchResultFile + L" ]; do sleep 0.1; i=$((i+1)); done; " +
        L"cat " + kBatchResultFile + L" 2>/dev/null";
    auto raw = Adb::Shell(shellCmd, 8000);
    if (!raw) return out;
    std::wistringstream iss(*raw);
    std::wstring line;
    while (std::getline(iss, line))
    {
        auto eq = line.find(L'=');
        if (eq == std::wstring::npos || eq == 0) continue;
        auto k = Config::WideToUtf8(Util::Trim(line.substr(0, eq)));
        auto v = Util::ParseInt(line.substr(eq + 1));
        if (v && !k.empty() && k[0] != '_') out[k] = *v;
    }
    return out;
}

bool Mtk::SetBacklight(int value)
{
    int clamped = std::clamp(value, 1, 100);
    if (!RunMtkSync({ L"set", L"g_disp__disp_back_light", std::to_wstring(clamped), L"3" }, true))
        return false;
    PutGlobal(L"picture_backlight", clamped);
    PutGlobal(L"xiaomi_picture_backlight", clamped);
    return true;
}

bool Mtk::SetColorGains(int r, int g, int b)
{
    if (r < 524 || r > 1524 || g < 524 || g > 1524 || b < 524 || b > 1524) return false;
    if (!JniSet(L"g_video__clr_temp", 0, 3)) return false;
    PutGlobal(L"picture_color_temperature", 0);
    if (!RunMtkSync({ L"setColorGains", std::to_wstring(r), std::to_wstring(g), std::to_wstring(b) }, true))
        return false;
    PutGlobal(L"picture_red_gain", r);
    PutGlobal(L"picture_green_gain", g);
    PutGlobal(L"picture_blue_gain", b);
    return true;
}

bool Mtk::SetHdrToneMapping(int mtkValue)
{
    return RunMtkSync({ L"setHdrToneMapping", std::to_wstring(mtkValue), L"3" }, true);
}

bool Mtk::SetSoundOutput(int deviceId)
{
    if (!RunMtkSync({ L"setSoundOutput", std::to_wstring(deviceId) }, false)) return false;
    PutGlobal(L"mitv.settings.db.sound.device.output_device", deviceId);
    return true;
}

bool Mtk::SetScreenLight(int mode, int illumination, int colorTemp, int colorValue)
{
    if (mode < 0 || mode > 4 || illumination < 0 || illumination > 14 ||
        colorTemp < 0 || colorTemp > 2 || colorValue < 0 || colorValue > 4)
        return false;
    PutGlobal(L"atmosphere_light_switcher_pm2", mode);
    PutGlobal(L"atmosphere_light_illumination", illumination);
    PutGlobal(L"atmosphere_light_color_temp", colorTemp);
    PutGlobal(L"atmosphere_light_color_value", colorValue);

    std::vector<std::wstring> args = {
        std::wstring(L"CLASSPATH=") + kLedJarPath,
        kProcessPath, kCacheDir,
        L"ColorfulLedTool",
    };
    switch (mode)
    {
    case 0:
        args.push_back(L"lighting");
        args.push_back(std::to_wstring(illumination));
        args.push_back(std::to_wstring(colorTemp));
        break;
    case 1: args.push_back(L"ambient"); break;
    case 2:
        args.push_back(L"solid");
        args.push_back(std::to_wstring(illumination));
        args.push_back(std::to_wstring(colorValue));
        break;
    case 3: args.push_back(L"cycle"); break;
    default: args.push_back(L"off"); break;
    }
    return Adb::TvServiceRun(args).has_value();
}

bool Mtk::SetBackLight(int mode, int color)
{
    if (mode < 0 || mode > 5 || color < 0 || color > 11)
        return false;
    if (mode == 5)
    {
        PutGlobal(L"atmosphere_light_switcher", 1);
        PutGlobal(L"atmosphere_light_same_color", 1);
        PutGlobal(L"picture_pixel_report_en", 1);
        return Mtk::JniSet(L"g_video__pixel_report_en", 1, 3);
    }
    Mtk::JniSet(L"g_video__pixel_report_en", 0, 3);
    PutGlobal(L"atmosphere_light_same_color", 0);
    PutGlobal(L"picture_pixel_report_en", 0);
    if (mode == 0)
    {
        PutGlobal(L"atmosphere_light_switcher", 0);
        return Adb::TvServiceRun({
            std::wstring(L"CLASSPATH=") + kLedJarPath,
            kProcessPath, kCacheDir,
            L"ColorfulLedTool", L"raw", L"0", L"1"
        }).has_value();
    }
    PutGlobal(L"atmosphere_light_switcher", 1);
    PutGlobal(L"atmosphere_light_effect", mode - 1);
    if (mode == 1 || mode == 2)
        PutGlobal(L"atmosphere_light_preset_color", color);
    int hwColor = (mode == 1 || mode == 2) ? (color + 1) : 1;
    return Adb::TvServiceRun({
        std::wstring(L"CLASSPATH=") + kLedJarPath,
        kProcessPath, kCacheDir,
        L"ColorfulLedTool", L"raw", std::to_wstring(mode), std::to_wstring(hwColor)
    }).has_value();
}

void Mtk::RefreshPQ()
{
    Adb::Shell(L"am broadcast -a com.xiaomi.mitv.action.PIC_MODE_CHANGED --ei picmode 7");
}

void Mtk::RefreshGameUi()
{
    Adb::Shell(L"am broadcast -a mitv.picture.change.picmode --user all");
}

bool VolDirect::Set(int value)
{
    auto result = Adb::TvServiceRun({
        std::wstring(L"CLASSPATH=") + kVolJarPath,
        kProcessPath, kCacheDir,
        L"VolDirectTool", L"set", L"3",
        std::to_wstring(std::clamp(value, 0, 100)),
    });
    return result.has_value();
}

std::optional<std::pair<int, int>> Device::QueryVolume()
{
    auto output = Adb::Shell(L"cmd media_session volume --stream 3 --get");
    return output ? ParseVolume(*output) : std::nullopt;
}

bool Device::SwitchSource(int sourceId)
{
    if (!GPro::IsValidSource(sourceId)) return false;
    Adb::Shell(L"am force-stop com.xiaomi.mitv.tvplayer");
    auto res = Adb::Shell(
        L"am start -a com.xiaomi.mitv.tvplayer.EXTSRC_PLAY "
        L"-n com.xiaomi.mitv.tvplayer/.ExternalSourceActivity "
        L"--ei input " + std::to_wstring(sourceId) + L" -f 0x10000000");
    return res.has_value();
}

bool Device::SetParamAdb(std::string const& key, int value, GPro::MonitorState const& currentState)
{
    if (key == "picture_mode") return PutGlobal(L"picture_mode", value);
    if (key == "light_sensor")
    {
        int v = value == 1 ? 1 : 0;
        if (!Mtk::JniSet(L"g_video__light_sensor_switch", v, 1)) return false;
        return PutGlobal(L"tv_picture_light_sensor", v);
    }
    if (key == "backlight") return Mtk::SetBacklight(value);
    if (key == "black_level") return PutGlobal(L"picture_brightness", std::clamp(value, 0, 100));
    if (key == "contrast") return PutGlobal(L"picture_contrast", std::clamp(value, 0, 100));
    if (key == "saturation") return PutGlobal(L"picture_saturation", std::clamp(value, 0, 100));
    if (key == "hue") return PutGlobal(L"picture_hue", std::clamp(value, 0, 100));
    if (key == "sharpness") return PutGlobal(L"picture_sharpness", std::clamp(value, 0, 100));

    if (key == "color_temp")
    {
        int mtk = GPro::XiaomiToMtkColorTemp(value);
        if (mtk < 0) return false;
        if (!Mtk::JniSet(L"g_video__clr_temp", mtk)) return false;
        PutGlobal(L"picture_color_temperature", mtk);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "local_dimming")
    {
        int v = std::clamp(value, 0, 3);
        if (!Mtk::JniSet(L"g_video__vid_local_dimming", v)) return false;
        PutGlobal(L"picture_local_dimming", v);
        PutGlobal(L"tv_picture_video_local_dimming", v);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "hdr_tone_mapping")
    {
        int mtk = GPro::HdrToneUiToMtk(value);
        if (mtk < 0) return false;
        if (!Mtk::SetHdrToneMapping(mtk)) return false;
        PutGlobal(L"picture_hdr_tone_mapping", mtk);
        PutGlobal(L"settings_display_hdr_color_tone", value);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "dynamic_definition")
    {
        int v = value == 1 ? 1 : 0;
        if (!Mtk::JniSet(L"g_video__vid_insert_black", v)) return false;
        PutGlobal(L"picture_dynamic_definition", v);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "black_stretch")
    {
        int v = std::clamp(value, 0, 3);
        auto cur = Mtk::BatchGetJni({ L"g_video__vid_gamma_mode" });
        int gammaVal = cur.count("g_video__vid_gamma_mode") ? cur["g_video__vid_gamma_mode"] : 0;
        int packed = ((v & 0xFF) << 8) | (gammaVal & 0xFF);
        if (!Mtk::JniSet(L"g_video__vid_gamma_mode", packed)) return false;
        PutGlobal(L"picture_gamma_mode", packed);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "memc")
    {
        int v = std::clamp(value, 0, 4);
        if (GPro::IsMemcGamePictureMode(currentState.pictureMode))
        {
            if (!Mtk::JniSet(L"g_video__vid_game_mode_with_memc_switch", v)) return false;
            PutGlobal(L"tv_picture_game_mode_with_memc_switch", v);
            PutGlobal(L"tv_picture_advanced_settings_game_mode_with_memc", v);
        }
        else
        {
            if (!Mtk::JniSet(L"g_video__vid_mjc_effect", v)) return false;
            PutGlobal(L"tv_picture_advance_video_mjc_effect", v);
        }
        PutGlobal(L"com.xiaomi.mitv.settings.SAVE_MEMC_VALUE", v);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "response_time")
    {
        int v = std::clamp(value, 1, 3);
        if (!Mtk::JniSet(L"g_video__vid_od_response_time", v)) return false;
        PutGlobal(L"picture_response_time", v);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "gamut")
    {
        int v = std::clamp(value, 0, 7);
        if (!Mtk::JniSet(L"g_video__vid_gamut_mapping_mode", v)) return false;
        PutGlobal(L"tv_picture_advanced_video_color_space", v);
        PutGlobal(L"tv_picture_video_color_space", v);
        Mtk::RefreshPQ();
        return true;
    }
    if (key == "freesync" || key == "mode_320")
    {
        bool isDp = GPro::IsDpSource(currentState.source);
        if (isDp)
        {
            if (key == "freesync")
            {
                int v = value == 1 ? 1 : 0;
                bool okA = Mtk::JniSet(L"g_video__dp_adaptive_sync", v);
                bool okB = Mtk::JniSet(L"g_video__freesync_switch", v);
                Mtk::RefreshPQ();
                return okA || okB;
            }
            bool ok = Mtk::JniSet(L"g_fusion_picture__dp_edid_version", value == 1 ? 3 : 2);
            Mtk::RefreshPQ();
            return ok;
        }
        auto jni = Mtk::BatchGetJni({ L"g_fusion_picture__hdmi_edid_version", L"g_video__freesync_switch" });
        int edid = jni.count("g_fusion_picture__hdmi_edid_version") ? jni["g_fusion_picture__hdmi_edid_version"] : 1;
        int fs = jni.count("g_video__freesync_switch") ? jni["g_video__freesync_switch"] : 0;
        auto flags = GPro::ParseHdmiEdidFlags(edid, fs);
        bool want320 = (key == "mode_320") ? (value == 1) : flags.mode320;
        bool wantFs  = (key == "freesync") ? (value == 1) : flags.freesync;
        Mtk::JniSet(L"g_video__freesync_switch", wantFs ? 3 : 0);
        Mtk::JniSet(L"g_fusion_picture__hdmi_edid_version", GPro::HdmiEdidFor(want320, wantFs));
        Mtk::RefreshPQ();
        return true;
    }

    auto putGameUi = [](std::wstring const& sk, int val) {
        if (!PutGlobal(sk, val)) return false;
        Mtk::RefreshGameUi();
        return true;
    };
    if (key == "crosshair") return putGameUi(L"front_sight_index", std::clamp(value, 0, 5));
    if (key == "dynamic_crosshair") return putGameUi(L"mt_game_dynamic_ft", value == 1 ? 1 : 0);
    if (key == "sniper_scope") return putGameUi(L"mt_game_scope", value);
    if (key == "sniper_night") return putGameUi(L"mt_game_scope_night", value == 1 ? 1 : 0);
    if (key == "fps_counter") return putGameUi(L"monitor_menu_fps_counter", std::clamp(value, 0, 2));
    if (key == "fps_counter_legacy") return putGameUi(L"key_free_sync_frame_enable", value == 1 ? 1 : 0);
    if (key == "stopwatch") return putGameUi(L"monitor_menu_stopwatch", value == 1 ? 1 : 0);
    if (key == "game_timer") return putGameUi(L"monitor_menu_timer", value);
    if (key == "sound_output") return Mtk::SetSoundOutput(value);
    if (key == "volume") return VolDirect::Set(value);
    if (key == "muted") return Adb::Shell(L"input keyevent KEYCODE_VOLUME_MUTE").has_value();
    return false;
}

bool Device::SendKeyAdb(std::string const& keycode)
{
    if (keycode.empty()) return false;
    return Adb::Shell(L"input keyevent " + Config::Utf8ToWide(keycode)).has_value();
}

bool Device::ResetPictureModeAdb()
{
    if (!Mtk::JniSet(L"g_fusion_picture__pic_reset_def_bypicmode", 0, 3)) return false;
    Mtk::RefreshPQ();
    return true;
}

bool Device::QueryQuickStateAdb(GPro::MonitorState& s)
{
    auto vals = ReadGlobalBatch({
        "mitv.tvplayer.hdmi.last.source",
        "xiaomi_picture_backlight",
        "picture_backlight",
        "picture_mode",
        "picture_preset_scenario",
        "picture_local_dimming",
        "power_picture_off",
    });
    if (vals.empty()) return false;
    if (vals.count("mitv.tvplayer.hdmi.last.source")) s.source = vals["mitv.tvplayer.hdmi.last.source"];
    if (vals.count("xiaomi_picture_backlight") && vals["xiaomi_picture_backlight"] >= 1)
        s.backlight = vals["xiaomi_picture_backlight"];
    else if (vals.count("picture_backlight") && vals["picture_backlight"] >= 1)
        s.backlight = vals["picture_backlight"];
    if (vals.count("picture_mode")) s.pictureMode = vals["picture_mode"];
    if (vals.count("picture_preset_scenario")) s.pictureScenario = vals["picture_preset_scenario"];
    if (vals.count("picture_local_dimming")) s.localDimming = std::clamp(vals["picture_local_dimming"], 0, 3);
    if (vals.count("power_picture_off")) s.screenOff = (vals["power_picture_off"] == 0);
    s.monitorHdr = GPro::IsHdrPictureMode(s.pictureScenario >= 0 ? s.pictureScenario : s.pictureMode);

    if (auto vol = QueryVolume())
    {
        s.volume = vol->first;
        s.volumeMax = vol->second > 0 ? vol->second : 100;
        if (vol->first > 0) s.muted = false;
    }
    return true;
}

bool Device::QueryFullStateAdb(GPro::MonitorState& s)
{
    if (!QueryQuickStateAdb(s)) return false;

    auto vals = ReadGlobalBatch({
        "tv_picture_light_sensor",
        "picture_brightness", "picture_contrast", "picture_saturation", "picture_hue", "picture_sharpness",
        "picture_color_temperature", "picture_red_gain", "picture_green_gain", "picture_blue_gain",
        "picture_hdr_tone_mapping", "settings_display_hdr_color_tone", "picture_dynamic_definition", "picture_gamma_mode",
        "tv_picture_advance_video_mjc_effect", "picture_response_time", "tv_picture_advanced_video_color_space",
        "front_sight_index", "mt_game_dynamic_ft", "mt_game_scope", "mt_game_scope_night",
        "monitor_menu_fps_counter", "key_free_sync_frame_enable", "monitor_menu_stopwatch", "monitor_menu_timer",
        "atmosphere_light_switcher_pm2", "atmosphere_light_illumination",
        "atmosphere_light_color_temp", "atmosphere_light_color_value",
        "atmosphere_light_switcher", "atmosphere_light_effect",
        "atmosphere_light_preset_color", "atmosphere_light_same_color",
        "mitv.settings.db.sound.device.output_device",
    });

    auto jni = Mtk::BatchGetJni({
        L"g_disp__disp_back_light",
        L"g_video__vid_local_dimming",
        L"g_video__clr_temp",
        L"g_video__vid_gamut_mapping_mode",
        L"g_video__vid_hdr_tone_mapping_mode",
        L"g_video__light_sensor_switch",
        L"g_video__vid_gamma_mode",
        L"g_video__vid_mjc_effect",
        L"g_video__vid_game_mode_with_memc_switch",
        L"g_fusion_picture__hdmi_edid_version",
        L"g_video__freesync_switch",
        L"g_fusion_picture__dp_edid_version",
        L"g_video__dp_adaptive_sync",
    });

    if (jni.count("g_disp__disp_back_light")) s.backlight = std::clamp(jni["g_disp__disp_back_light"], 1, 100);
    if (jni.count("g_video__vid_local_dimming")) s.localDimming = std::clamp(jni["g_video__vid_local_dimming"], 0, 3);
    if (jni.count("g_video__clr_temp")) s.colorTemp = GPro::MtkToXiaomiColorTemp(jni["g_video__clr_temp"]);
    else if (vals.count("picture_color_temperature")) s.colorTemp = GPro::MtkToXiaomiColorTemp(vals["picture_color_temperature"]);
    if (jni.count("g_video__vid_gamut_mapping_mode")) s.gamut = jni["g_video__vid_gamut_mapping_mode"];
    else if (vals.count("tv_picture_advanced_video_color_space")) s.gamut = vals["tv_picture_advanced_video_color_space"];
    if (jni.count("g_video__vid_hdr_tone_mapping_mode")) s.hdrToneMapping = GPro::HdrToneMtkToUi(jni["g_video__vid_hdr_tone_mapping_mode"]);
    else if (vals.count("settings_display_hdr_color_tone")) s.hdrToneMapping = vals["settings_display_hdr_color_tone"];
    if (jni.count("g_video__light_sensor_switch")) s.lightSensor = jni["g_video__light_sensor_switch"] == 1 ? 1 : 0;
    else if (vals.count("tv_picture_light_sensor")) s.lightSensor = vals["tv_picture_light_sensor"] == 1 ? 1 : 0;

    std::string memcKey = GPro::IsMemcGamePictureMode(s.pictureMode)
        ? "g_video__vid_game_mode_with_memc_switch" : "g_video__vid_mjc_effect";
    if (jni.count(memcKey)) s.memc = std::clamp(jni[memcKey], 0, 4);
    else if (vals.count("tv_picture_advance_video_mjc_effect")) s.memc = vals["tv_picture_advance_video_mjc_effect"];

    if (GPro::IsDpSource(s.source))
    {
        if (jni.count("g_fusion_picture__dp_edid_version")) s.mode320 = jni["g_fusion_picture__dp_edid_version"] == 3 ? 1 : 0;
        if (jni.count("g_video__dp_adaptive_sync")) s.freesync = jni["g_video__dp_adaptive_sync"] != 0 ? 1 : 0;
        else if (jni.count("g_video__freesync_switch")) s.freesync = jni["g_video__freesync_switch"] != 0 ? 1 : 0;
    }
    else
    {
        bool hasEdid = jni.count("g_fusion_picture__hdmi_edid_version") > 0;
        bool hasFs = jni.count("g_video__freesync_switch") > 0;
        if (hasEdid || hasFs)
        {
            int edid = hasEdid ? jni["g_fusion_picture__hdmi_edid_version"] : -1;
            int fs = hasFs ? jni["g_video__freesync_switch"] : 0;
            bool knownEdid = (edid == 1 || edid == 3 || edid == 5 || edid == 6);
            if (hasEdid) s.mode320 = (edid == 5 || edid == 6) ? 1 : 0;
            bool fsOn = (hasFs && fs != 0) || (knownEdid && (edid == 3 || edid == 5));
            s.freesync = fsOn ? 1 : 0;
        }
    }

    auto setIf = [&](char const* k, int& dst) { if (vals.count(k)) dst = vals[k]; };
    setIf("picture_brightness", s.blackLevel);
    setIf("picture_contrast", s.contrast);
    setIf("picture_saturation", s.saturation);
    setIf("picture_hue", s.hue);
    setIf("picture_sharpness", s.sharpness);
    setIf("picture_red_gain", s.redGain);
    setIf("picture_green_gain", s.greenGain);
    setIf("picture_blue_gain", s.blueGain);
    setIf("picture_dynamic_definition", s.dynamicDefinition);
    if (jni.count("g_video__vid_gamma_mode")) s.blackStretch = std::clamp((jni["g_video__vid_gamma_mode"] >> 8) & 0xFF, 0, 3);
    else if (vals.count("picture_gamma_mode")) s.blackStretch = std::clamp((vals["picture_gamma_mode"] >> 8) & 0xFF, 0, 3);
    setIf("picture_response_time", s.responseTime);

    setIf("front_sight_index", s.crosshair);
    setIf("mt_game_dynamic_ft", s.dynamicCrosshair);
    setIf("mt_game_scope", s.sniperScope);
    setIf("mt_game_scope_night", s.sniperNight);
    setIf("monitor_menu_fps_counter", s.fpsCounter);
    setIf("key_free_sync_frame_enable", s.fpsCounterLegacy);
    setIf("monitor_menu_stopwatch", s.stopwatch);
    setIf("monitor_menu_timer", s.gameTimer);

    setIf("atmosphere_light_switcher_pm2", s.lightMode);
    setIf("atmosphere_light_illumination", s.lightBrightness);
    setIf("atmosphere_light_color_temp", s.lightTemp);
    setIf("atmosphere_light_color_value", s.lightColor);
    if (vals.count("atmosphere_light_switcher"))
    {
        if (vals["atmosphere_light_switcher"] == 0)
            s.backLightMode = 0;
        else if (vals.count("atmosphere_light_same_color") && vals["atmosphere_light_same_color"] == 1)
            s.backLightMode = 5;
        else
            s.backLightMode = std::clamp((vals.count("atmosphere_light_effect") ? vals["atmosphere_light_effect"] : 0) + 1, 1, 4);
    }
    if (vals.count("atmosphere_light_preset_color"))
        s.backLightColor = std::clamp(vals["atmosphere_light_preset_color"], 0, 11);
    if (vals.count("mitv.settings.db.sound.device.output_device"))
    {
        int so = vals["mitv.settings.db.sound.device.output_device"];
        s.soundOutput = (so == 3) ? 8 : so;
    }

    s.fullStateLoaded = true;
    return true;
}

Device::PresetApplySummary Device::ApplyPresetAdb(
    std::map<std::string, int> const& payload,
    GPro::MonitorState const& currentState)
{
    PresetApplySummary summary{};
    GPro::MonitorState working = currentState;

    auto record = [&](bool ok) { if (ok) ++summary.applied; else ++summary.failed; };

    // 1. Source
    bool sourceChanged = false;
    if (auto it = payload.find("source"); it != payload.end() && it->second != working.source)
    {
        bool ok = SwitchSource(it->second);
        record(ok);
        if (ok)
        {
            working.source = it->second;
            sourceChanged = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
        }
    }

    // 2. Display sync (FreeSync & 320Hz MUST precede picture_mode! Skip if already at target to avoid HPD black screen)
    bool hasFs = payload.count("freesync") > 0;
    bool has320 = payload.count("mode_320") > 0;
    if (hasFs || has320)
    {
        if (GPro::IsDpSource(working.source))
        {
            if (hasFs && (sourceChanged || payload.at("freesync") != working.freesync))
                record(SetParamAdb("freesync", payload.at("freesync"), working));
            if (has320 && (sourceChanged || payload.at("mode_320") != working.mode320))
                record(SetParamAdb("mode_320", payload.at("mode_320"), working));
        }
        else
        {
            bool want320 = has320 ? (payload.at("mode_320") == 1) : (working.mode320 == 1);
            bool wantFs = hasFs ? (payload.at("freesync") == 1) : (working.freesync == 1);
            if (sourceChanged || want320 != (working.mode320 == 1) || wantFs != (working.freesync == 1))
            {
                bool ok = Mtk::JniSet(L"g_video__freesync_switch", wantFs ? 3 : 0) &&
                          Mtk::JniSet(L"g_fusion_picture__hdmi_edid_version", GPro::HdmiEdidFor(want320, wantFs));
                Mtk::RefreshPQ();
                record(ok);
            }
        }
    }

    bool hasFull = working.fullStateLoaded && !sourceChanged;
    auto currentParam = [&](std::string_view key) -> std::optional<int>
    {
        if (sourceChanged) return std::nullopt;
        if (key == "picture_mode") return working.pictureMode;
        if (key == "backlight") return working.backlight;
        if (key == "volume") return working.volume;
        if (!hasFull) return std::nullopt;
        if (key == "light_sensor") return working.lightSensor;
        if (key == "black_level") return working.blackLevel;
        if (key == "contrast") return working.contrast;
        if (key == "saturation") return working.saturation;
        if (key == "hue") return working.hue;
        if (key == "sharpness") return working.sharpness;
        if (key == "color_temp") return working.colorTemp;
        if (key == "local_dimming") return working.localDimming;
        if (key == "hdr_tone_mapping") return working.hdrToneMapping;
        if (key == "dynamic_definition") return working.dynamicDefinition;
        if (key == "black_stretch") return working.blackStretch;
        if (key == "memc") return working.memc;
        if (key == "response_time") return working.responseTime;
        if (key == "gamut") return working.gamut;
        if (key == "crosshair") return working.crosshair;
        if (key == "dynamic_crosshair") return working.dynamicCrosshair;
        if (key == "sniper_scope") return working.sniperScope;
        if (key == "sniper_night") return working.sniperNight;
        if (key == "fps_counter") return working.fpsCounter;
        if (key == "fps_counter_legacy") return working.fpsCounterLegacy;
        if (key == "stopwatch") return working.stopwatch;
        if (key == "game_timer") return working.gameTimer;
        if (key == "sound_output") return working.soundOutput;
        return std::nullopt;
    };

    // 3. Picture mode (resets defaults on firmware — MUST precede picture params!)
    bool pictureModeChanged = false;
    if (auto it = payload.find("picture_mode"); it != payload.end())
    {
        auto cur = currentParam("picture_mode");
        if (!cur || *cur != it->second)
        {
            bool ok = SetParamAdb("picture_mode", it->second, working);
            record(ok);
            if (ok)
            {
                working.pictureMode = it->second;
                pictureModeChanged = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
            }
        }
    }

    // 4. Picture params (when picture_mode changes, firmware resets picture defaults so write all)
    for (char const* key : {
            "light_sensor", "backlight", "black_level", "contrast",
            "saturation", "hue", "sharpness", "color_temp" })
    {
        if (auto it = payload.find(key); it != payload.end())
        {
            auto cur = pictureModeChanged ? std::nullopt : currentParam(key);
            if (!cur || *cur != it->second)
                record(SetParamAdb(key, it->second, working));
        }
    }

    if (payload.count("color_temp") && payload.at("color_temp") == 3 &&
        payload.count("red_gain") && payload.count("green_gain") && payload.count("blue_gain"))
    {
        int r = payload.at("red_gain");
        int g = payload.at("green_gain");
        int b = payload.at("blue_gain");
        bool needGains = sourceChanged || pictureModeChanged || !hasFull ||
                         r != working.redGain || g != working.greenGain || b != working.blueGain;
        if (needGains)
            record(Mtk::SetColorGains(r, g, b));
    }

    for (char const* key : {
            "local_dimming", "hdr_tone_mapping", "dynamic_definition", "black_stretch",
            "memc", "response_time", "gamut" })
    {
        if (auto it = payload.find(key); it != payload.end())
        {
            if (std::string_view(key) == "hdr_tone_mapping" && !GPro::IsHdrPictureMode(working.pictureMode))
                continue;
            auto cur = pictureModeChanged ? std::nullopt : currentParam(key);
            if (!cur || *cur != it->second)
                record(SetParamAdb(key, it->second, working));
        }
    }

    // 5. Game tools
    for (char const* key : {
            "crosshair", "dynamic_crosshair", "sniper_scope", "sniper_night",
            "fps_counter", "fps_counter_legacy", "stopwatch", "game_timer" })
    {
        if (auto it = payload.find(key); it != payload.end())
        {
            bool overlay = (std::string_view(key) == "crosshair" || std::string_view(key) == "dynamic_crosshair" ||
                            std::string_view(key) == "sniper_scope" || std::string_view(key) == "sniper_night");
            if (overlay && it->second != 0 && !GPro::IsGamePictureMode(working.pictureMode))
                continue;
            auto cur = currentParam(key);
            if (!cur || *cur != it->second)
                record(SetParamAdb(key, it->second, working));
        }
    }

    // 6. Screen light / 25-model back RGB light
    if (payload.count("back_light_mode"))
    {
        int blm = payload.at("back_light_mode");
        int blc = payload.count("back_light_color") ? payload.at("back_light_color") : 0;
        bool needBackLight = !hasFull || blm != working.backLightMode || blc != working.backLightColor;
        if (needBackLight)
            record(Mtk::SetBackLight(blm, blc));
    }
    else if (payload.count("light_mode"))
    {
        int lm = payload.at("light_mode");
        int li = payload.count("light_brightness") ? payload.at("light_brightness") : 9;
        int lt = payload.count("light_temp") ? payload.at("light_temp") : 1;
        int lc = payload.count("light_color") ? payload.at("light_color") : 0;
        bool needLight = !hasFull || lm != working.lightMode || li != working.lightBrightness ||
                         lt != working.lightTemp || lc != working.lightColor;
        if (needLight)
            record(Mtk::SetScreenLight(lm, li, lt, lc));
    }

    // 7. Audio (sound output -> volume -> mute)
    if (auto it = payload.find("sound_output"); it != payload.end())
    {
        auto cur = currentParam("sound_output");
        if (!cur || *cur != it->second)
            record(SetParamAdb("sound_output", it->second, working));
    }
    if (auto it = payload.find("volume"); it != payload.end())
    {
        if (sourceChanged || it->second != working.volume)
            record(VolDirect::Set(it->second));
    }
    if (auto it = payload.find("muted"); it != payload.end())
    {
        if (sourceChanged || (it->second == 1) != working.muted)
            record(SetParamAdb("muted", it->second, working));
    }
    return summary;
}

std::wstring Device::GenerateRandomToken(size_t length)
{
    constexpr wchar_t kAlphabet[] = L"ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    constexpr size_t kAlphabetLen = sizeof(kAlphabet) / sizeof(wchar_t) - 1;
    std::wstring out;
    out.reserve(length);
    HCRYPTPROV prov = 0;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
    {
        std::vector<BYTE> buf(length);
        if (CryptGenRandom(prov, static_cast<DWORD>(buf.size()), buf.data()))
        {
            for (BYTE b : buf)
                out.push_back(kAlphabet[b % kAlphabetLen]);
        }
        CryptReleaseContext(prov, 0);
    }
    return out;
}

bool Device::InstallCompanionApp(
    std::wstring const& adbAddress,
    std::wstring const& token,
    std::function<void(std::wstring const&)> const& onProgress,
    std::wstring& outError)
{
    auto report = [&](wchar_t const* msg) {
        if (onProgress) onProgress(msg);
    };

    if (!Adb::Binary())
    {
        outError = L"未找到 adb.exe，请检查安装目录";
        return false;
    }

    auto apk = FindAsset(L"GProControlBLE.apk");
    if (apk.empty())
    {
        outError = L"未找到内置 GProControlBLE.apk（请确保 Assets 目录完整）";
        return false;
    }

    report(L"1/5 正在连接显示器 ADB…");
    if (!Adb::ConnectTo(adbAddress))
    {
        outError = L"无法连接显示器 ADB，请确认 IP 正确且显示器已开启网络 ADB 调试";
        return false;
    }

    report(L"2/5 正在推送并安装伴侣 App…");
    if (!Adb::InstallApkOn(adbAddress, apk))
    {
        outError = L"APK 安装失败，请核对 ADB 授权和安装包签名。签名冲突时请保留旧版及设置";
        return false;
    }

    // The APK contains its own runtime assets. Its service stages and retries them.
    report(L"3/5 正在授予蓝牙与通知权限…");
    constexpr wchar_t kPkg[] = L"com.gprocontrol.preview";
    for (auto permission : { L"BLUETOOTH_ADVERTISE", L"BLUETOOTH_CONNECT", L"BLUETOOTH_SCAN", L"POST_NOTIFICATIONS" })
    {
        if (!Adb::ShellOn(adbAddress, std::wstring(L"pm grant ") + kPkg + L" android.permission." + permission))
        {
            outError = std::wstring(L"授权失败：") + permission;
            return false;
        }
    }
    report(L"4/5 正在配置后台保活白名单…");
    if (!Adb::ShellOn(adbAddress, std::wstring(L"cmd deviceidle whitelist +") + kPkg))
    {
        outError = L"添加后台白名单失败";
        return false;
    }

    report(L"5/5 正在同步随机配对 Token 并启动服务…");
    std::string tokenUtf8 = Config::WideToUtf8(token);
    constexpr wchar_t kHex[] = L"0123456789abcdef";
    std::wstring tokenHex;
    tokenHex.reserve(tokenUtf8.size() * 2);
    for (unsigned char c : tokenUtf8)
    {
        tokenHex.push_back(kHex[(c >> 4) & 0xF]);
        tokenHex.push_back(kHex[c & 0xF]);
    }
    auto result = Adb::ShellOn(adbAddress,
        L"am broadcast --include-stopped-packages -a com.gprocontrol.preview.ACTION_SET_TOKEN "
        L"-n 'com.gprocontrol.preview/com.gprocontrol.ble.MainActivity$TokenReceiver' --es token_hex " + tokenHex);
    if (!result || !std::regex_search(*result, std::wregex(LR"(Broadcast completed: result=-1([,\s]|$))")))
    {
        outError = L"未收到显示器的配对确认";
        return false;
    }
    auto launch = Adb::ShellOn(adbAddress, std::wstring(L"am start -W -n ") + kPkg + L"/com.gprocontrol.ble.MainActivity", 15000);
    if (!launch || launch->find(L"Status: ok") == std::wstring::npos)
    {
        outError = L"配对已写入，但应用启动未确认，请在显示器查看配对码";
        return false;
    }
    return true;
}
