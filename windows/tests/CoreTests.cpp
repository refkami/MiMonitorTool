#include "../BleProtocolCore.h"
#include "../MonitorTypes.h"
#include "../PanelPlacement.h"
#include "../PresetEngine.h"
#include "../UpdateCore.h"
#include "../LatestWrite.h"
#include "../VolumeKeyPolicy.h"
#include "../VolumeSyncQueue.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace GPro;

static int g_passed = 0;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::cerr << "FAIL at line " << __LINE__ << ": " << #expr << "\n"; \
        return 1; \
    } \
    ++g_passed; \
} while (0)

static int TestLatestWrite()
{
    LatestWrite q;
    auto first=q.Submit(10);
    CHECK(first && q.Current(*first));
    for (int i=1;i<=100000;i++) if(q.Submit(i)) return 1;
    CHECK(!q.Current(*first));
    auto last=q.Finish(*first);
    CHECK(last && last->value==100000 && q.Current(*last));
    q.Reset();
    auto next=q.Submit(25);
    CHECK(!q.Finish(*last) && next && q.Current(*next));
    CHECK(!q.Submit(61) && !q.Submit(25));
    CHECK(!q.Finish(*next) && !q.Busy());
    return 0;
}

static int TestMonitorMappings()
{
    // Color temp round-trip
    for (int ui : { 0, 1, 2, 3, 4, 5, 8 })
    {
        int mtk = XiaomiToMtkColorTemp(ui);
        CHECK(mtk >= 0);
        CHECK(MtkToXiaomiColorTemp(mtk) == ui);
    }
    CHECK(XiaomiToMtkColorTemp(99) == -1);

    // HDR tone mapping round-trip
    for (int ui : { 0, 1, 2, 3 })
    {
        int mtk = HdrToneUiToMtk(ui);
        CHECK(mtk >= 0);
        CHECK(HdrToneMtkToUi(mtk) == ui);
    }

    // Picture mode grouping & SDR/HDR routing
    CHECK(PrimaryPictureMode(14) == 14);
    CHECK(PrimaryPictureMode(18) == 14);
    CHECK(PrimaryPictureMode(73) == 14);
    CHECK(PrimaryPictureMode(34) == 14);
    CHECK(PrimaryPictureMode(10) == 10);
    CHECK(PrimaryPictureMode(16) == 10);
    CHECK(PrimaryPictureMode(64) == 10);
    CHECK(PrimaryPictureMode(25) == 10);
    CHECK(PrimaryPictureMode(9)  == 9);
    CHECK(PrimaryPictureMode(17) == 9);

    CHECK(ResolveTargetPictureMode(14, true)  == 18);
    CHECK(ResolveTargetPictureMode(10, true)  == 16);
    CHECK(ResolveTargetPictureMode(9,  true)  == 17);
    CHECK(ResolveTargetPictureMode(18, false) == 14);
    CHECK(ResolveTargetPictureMode(16, false) == 10);
    CHECK(ResolveTargetPictureMode(17, false) == 9);

    // HDMI EDID (320Hz, FreeSync) matrix
    CHECK(HdmiEdidFor(false, false) == 1);
    CHECK(HdmiEdidFor(false, true)  == 3);
    CHECK(HdmiEdidFor(true,  false) == 6);
    CHECK(HdmiEdidFor(true,  true)  == 5);

    auto f1 = ParseHdmiEdidFlags(5, 0);
    CHECK(f1.mode320 && f1.freesync);
    auto f2 = ParseHdmiEdidFlags(6, 0);
    CHECK(f2.mode320 && !f2.freesync);
    auto f3 = ParseHdmiEdidFlags(3, 0);
    CHECK(!f3.mode320 && f3.freesync);
    return 0;
}

static int TestPresetEngine()
{
    PresetStore store;
    CHECK(store.Presets().size() == 4);
    CHECK(store.FindById("office") != nullptr);
    CHECK(store.FindById("fps_game") != nullptr);

    // SDR vs HDR strict dual-slot isolation
    auto const* fps = store.FindById("fps_game");
    auto sdrPayload = ComposePresetPayload(*fps, false);
    auto hdrPayload = ComposePresetPayload(*fps, true);
    CHECK(sdrPayload.at("picture_mode") == 10);
    CHECK(sdrPayload.at("backlight") == 80);
    CHECK(sdrPayload.at("local_dimming") == 1);
    CHECK(sdrPayload.count("hdr_tone_mapping") == 0);
    CHECK(sdrPayload.at("freesync") == 1);
    CHECK(sdrPayload.at("crosshair") == 1);
    CHECK(sdrPayload.count("source") == 0); // inputSource disabled on default fps_game

    CHECK(hdrPayload.at("picture_mode") == 16);
    CHECK(hdrPayload.at("backlight") == 100);
    CHECK(hdrPayload.at("local_dimming") == 3);
    CHECK(hdrPayload.at("hdr_tone_mapping") == 1);

    // Cross-slot fallback: SDR-only snapshot applied under HDR routes ONLY picture_mode (no backlight leak)
    MonitorState snap{};
    snap.source = 29;
    snap.pictureMode = 14;
    snap.backlight = 35;
    snap.localDimming = 0;
    snap.volume = 22;
    PresetOptions opts{ true, false, false, false, true, true };
    auto customId = store.CreateFromSnapshot("仅SDR快照", snap, false, opts);
    auto const* custom = store.FindById(customId);
    CHECK(custom != nullptr);
    CHECK(custom->sdrPicture.populated && !custom->hdrPicture.populated);

    auto customSdr = ComposePresetPayload(*custom, false);
    CHECK(customSdr.at("backlight") == 35);
    CHECK(customSdr.at("source") == 29);
    CHECK(customSdr.at("volume") == 22);

    auto customHdr = ComposePresetPayload(*custom, true);
    CHECK(customHdr.at("picture_mode") == 18); // Routed 14 -> 18
    CHECK(customHdr.count("backlight") == 0);  // SDR backlight MUST NOT leak into HDR!
    CHECK(customHdr.at("source") == 29);

    // Update HDR slot from live HDR state
    snap.pictureMode = 18;
    snap.backlight = 92;
    snap.localDimming = 3;
    CHECK(store.UpdateSlotFromSnapshot(customId, snap, true));
    auto customHdr2 = ComposePresetPayload(*store.FindById(customId), true);
    CHECK(customHdr2.at("backlight") == 92);
    CHECK(customHdr2.at("local_dimming") == 3);

    // Clone, Reorder, Delete, Cycle, Baseline
    auto clonedId = store.Clone(customId);
    CHECK(clonedId.has_value());
    CHECK(store.MoveUp(*clonedId));
    CHECK(store.MoveDown(*clonedId));
    CHECK(store.Remove(*clonedId));

    store.CaptureBaselineIfUnset(snap, true);
    CHECK(store.Baseline().has_value());
    store.SetActivePresetId("office");
    CHECK(store.NextPresetId() == "fps_game");

    // Hotkey formatting & lookup
    HotkeyBinding hk{ kModControl | kModAlt, '2' };
    CHECK(hk.FormatUtf8() == "Ctrl+Alt+2");
    CHECK(store.FindByHotkey(hk) != nullptr);
    CHECK(store.FindByHotkey(hk)->id == "fps_game");

    // JSON round-trip & file persistence
    auto tmpPath = (std::filesystem::temp_directory_path() / "gprocontrol_presets_test.json").string();
    CHECK(store.SaveToFile(tmpPath));
    PresetStore loaded;
    CHECK(loaded.LoadFromFile(tmpPath));
    CHECK(loaded.Presets().size() == store.Presets().size());
    CHECK(loaded.ActivePresetId() == "office");
    CHECK(loaded.Baseline().has_value());
    CHECK(loaded.FindById(customId)->hdrPicture.values.at("backlight") == 92);
    std::remove(tmpPath.c_str());

    // Canonical hardware order guarantees freesync/mode_320 before picture_mode before backlight
    auto order = CanonicalApplyOrder();
    auto idxOf = [&](std::string const& k) {
        return static_cast<int>(std::find(order.begin(), order.end(), k) - order.begin());
    };
    CHECK(idxOf("source") < idxOf("freesync"));
    CHECK(idxOf("freesync") < idxOf("picture_mode"));
    CHECK(idxOf("mode_320") < idxOf("picture_mode"));
    CHECK(idxOf("picture_mode") < idxOf("backlight"));
    CHECK(idxOf("volume") < idxOf("muted"));
    return 0;
}

static int TestBleProtocol()
{
    CHECK(Ble::AuthLineUtf8("GProControlBLE") == "AUTH GProControlBLE\n");
    CHECK(!Ble::AuthLineUtf8("").has_value());
    CHECK(!Ble::AuthLineUtf8("bad\ntoken").has_value());

    CHECK(Ble::CommandLine(Ble::Command::State) == "STATE\n");
    CHECK(Ble::CommandLine(Ble::Command::FullState) == "FULLSTATE\n");
    CHECK(Ble::CommandLine(Ble::Command::Source, 29) == "SOURCE 29\n");
    CHECK(!Ble::CommandLine(Ble::Command::Source, 99).has_value());
    CHECK(Ble::SetParamLine("local_dimming", 3) == "SET local_dimming 3\n");
    CHECK(!Ble::SetParamLine("bad key", 1).has_value());
    CHECK(Ble::ColorGainsLine(1024, 1000, 980) == "COLORGAINS 1024 1000 980\n");
    CHECK(!Ble::ColorGainsLine(100, 1000, 1000).has_value());
    CHECK(Ble::LightLine(0, 9, 1, 0) == "LIGHT 0 9 1 0\n");
    CHECK(Ble::KeyLine("KEYCODE_HOME") == "KEY KEYCODE_HOME\n");

    std::string payloadJson = "{\"picture_mode\":16,\"backlight\":100,\"local_dimming\":3}";
    CHECK(Ble::PresetLine(payloadJson) == "PRESET " + payloadJson + "\n");

    // Chunked line framing across multiple notifications
    Ble::LineBuffer buf;
    std::vector<std::string> lines;
    std::string fullReply =
        "{\"ok\":true,\"cmd\":\"FULLSTATE\",\"source\":29,\"backlight\":78,\"volume\":34,"
        "\"volumeMax\":100,\"muted\":false,\"pictureMode\":16,\"localDimming\":3,\"isHdr\":true,"
        "\"freesync\":1,\"mode320\":0,\"crosshair\":2,\"lightMode\":1,\"soundOutput\":8}\n";
    for (size_t i = 0; i < fullReply.size(); i += 17)
    {
        size_t chunk = std::min<size_t>(17, fullReply.size() - i);
        CHECK(buf.Append(reinterpret_cast<uint8_t const*>(fullReply.data() + i), chunk, lines));
    }
    CHECK(lines.size() == 1);
    auto decoded = Ble::Decode(lines[0]);
    CHECK(decoded.has_value());
    CHECK(decoded->ok);
    CHECK(decoded->command == Ble::Command::FullState);
    CHECK(decoded->source == 29);
    CHECK(decoded->backlight == 78);
    CHECK(decoded->volume == 34);
    CHECK(decoded->localDimming == 3);
    CHECK(decoded->isHdr == true);
    CHECK(decoded->freesync == 1);
    CHECK(decoded->crosshair == 2);
    CHECK(decoded->soundOutput == 8);

    MonitorState state{};
    Ble::ApplyResponseToState(*decoded, state);
    CHECK(state.fullStateLoaded);
    CHECK(state.source == 29);
    CHECK(state.backlight == 78);
    CHECK(state.EffectiveHdr());
    CHECK(state.soundOutput == 8);
    CHECK(std::wstring(Ble::StatusText(Ble::Status::Ready, true)) == L"局域网已连接");
    CHECK(std::wstring(Ble::StatusText(Ble::Status::Ready, false)) == L"蓝牙已连接");

    PresetStore hdrStore;
    auto* cinema = hdrStore.FindById("cinema");
    CHECK(cinema != nullptr);
    CHECK(cinema->systemHdr == SystemHdrAction::ForceHdr);
    cinema->systemHdr = SystemHdrAction::ForceSdr;
    std::string serialized = hdrStore.SaveToJson();
    PresetStore reloaded;
    CHECK(reloaded.LoadFromJson(serialized));
    auto* cinema2 = reloaded.FindById("cinema");
    CHECK(cinema2 != nullptr);
    CHECK(cinema2->systemHdr == SystemHdrAction::ForceSdr);

    auto picOnly = ComposePictureSlotPayload(*cinema2, true);
    CHECK(picOnly.count("picture_mode") == 1);
    CHECK(picOnly.count("mode_320") == 0);
    CHECK(picOnly.count("freesync") == 0);
    CHECK(picOnly.count("source") == 0);
    return 0;
}

static int TestVolumeAndPlacement()
{
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    auto t = Clock::time_point{};
    auto due = CompanionVolumeDeadline(Clock::time_point::max(), t, 350ms);
    CHECK(due == t + 100ms);
    CHECK(CompanionVolumeDeadline(due, t + 90ms, 350ms) == due);
    CHECK(CompanionVolumeDeadline(due, t + 30ms, 0ms) == t + 30ms);
    CHECK(CompanionVolumeDeadline(due, t + 140ms, 350ms) <= t + 140ms);
    VolumeKeyPolicy policy;
    auto d1 = policy.Decide(VolumeKey::Up, true, false, true);
    CHECK(d1.consume && d1.action && d1.action->key == VolumeKey::Up && !d1.action->repeat);
    auto d2 = policy.Decide(VolumeKey::Up, false, false, true);
    CHECK(d2.consume && !d2.action);
    // Alt modifier bypasses capture to control Windows system volume in Direct mode
    auto d3 = policy.Decide(VolumeKey::Up, true, true, true);
    CHECK(!d3.consume && !d3.action);
    policy.Decide(VolumeKey::Up, false, true, true);

    // AltForMonitor mode: plain press passes through to system; Alt+Volume captures for monitor
    auto r1 = policy.Decide(VolumeKey::Down, true, false, false, true, VolumeKeyMode::AltForMonitor);
    CHECK(!r1.consume && !r1.action);
    policy.Decide(VolumeKey::Down, false, false, false, true, VolumeKeyMode::AltForMonitor);

    auto r2 = policy.Decide(VolumeKey::Down, true, true, false, true, VolumeKeyMode::AltForMonitor);
    CHECK(r2.consume && r2.action && r2.action->key == VolumeKey::Down && !r2.action->repeat);
    auto r3 = policy.Decide(VolumeKey::Down, false, false, false, true, VolumeKeyMode::AltForMonitor);
    CHECK(r3.consume && !r3.action); // Paired key-up consumed even if Alt released first

    // Other modifiers (e.g. Ctrl+Alt+Volume) are not captured
    auto r4 = policy.Decide(VolumeKey::Up, true, true, true, true, VolumeKeyMode::AltForMonitor);
    CHECK(!r4.consume && !r4.action);
    policy.Decide(VolumeKey::Up, false, true, true, true, VolumeKeyMode::AltForMonitor);

    VolumeStepAccelerator acc;
    CHECK(acc.Next(1, false, 1.0) == 1);
    CHECK(acc.Next(1, false, 1.1) == 2);
    CHECK(acc.Next(1, false, 1.2) == 5);

    auto anchor = PanelPlacement::FromMonitor({ 0, 0, 3840, 2160 }, { 0, 0, 3840, 2112 });
    auto pos = PanelPlacement::Place(anchor, 384, 520, 12);
    CHECK(pos.x == 3840 - 384 - 12);
    CHECK(pos.y == 2112 - 520 - 12);
    return 0;
}

static int TestMonitorModelDetection()
{
    CHECK(DetectMonitorModel("", "MiTV-MFFU1", "beekeeper", "", "XMI300A", "") == MonitorModel::RedmiGPro32U_2026);
    CHECK(DetectMonitorModel("27u_2025", "MiTV-MFFU1", "beekeeper", "", "XMI300A", "") == MonitorModel::RedmiGPro32U_2026);
    CHECK(DetectMonitorModel("", "MiTV-MFFU1", "beekeeper", "", "XMI27B3", "Redmi G Pro 27U") == MonitorModel::RedmiGPro27U_2025);
    CHECK(DetectMonitorModel("", "MiTV-MFFU1", "beekeeper", "", "XMI3009", "Redmi G Pro 27U") == MonitorModel::RedmiGPro27U_2026);
    CHECK(DetectMonitorModel("", "MiTV-MFFU1", "beekeeper", "", "", "") == MonitorModel::Auto);
    CHECK(DetectMonitorModel("", "", "", "REDMI显示器G Pro 32U", "", "") == MonitorModel::RedmiGPro32U_2026);
    CHECK(DetectMonitorModel("27u_2025", "", "", "", "", "") == MonitorModel::RedmiGPro27U_2025);
    CHECK(DetectMonitorModel("", "", "", "", "", "") == MonitorModel::Auto);

    auto cap25 = CapabilitiesFor(MonitorModel::RedmiGPro27U_2025);
    CHECK(!cap25.hasUsbC && !cap25.hasEarc && !cap25.hasGameTimer && !cap25.hasStopwatch && !cap25.hasDynamicDefinition && !cap25.hasBlackStretch);
    CHECK(cap25.fpsBinaryOnly && cap25.hasBackRgbLight);
    auto cap26 = CapabilitiesFor(MonitorModel::RedmiGPro27U_2026);
    CHECK(cap26.hasUsbC && cap26.hasEarc && cap26.hasGameTimer && cap26.hasStopwatch && cap26.hasDynamicDefinition && cap26.hasBlackStretch);
    CHECK(!cap26.fpsBinaryOnly && !cap26.hasBackRgbLight);
    auto cap32 = CapabilitiesFor(MonitorModel::RedmiGPro32U_2026);
    CHECK(cap32.hasUsbC && cap32.hasEarc && cap32.hasGameTimer && cap32.hasStopwatch && cap32.hasDynamicDefinition && cap32.hasBlackStretch);
    CHECK(!cap32.fpsBinaryOnly && !cap32.hasBackRgbLight);

    CHECK(ParseMonitorModel(MonitorModelKey(MonitorModel::RedmiGPro27U_2025)) == MonitorModel::RedmiGPro27U_2025);
    CHECK(ParseMonitorModel(MonitorModelKey(MonitorModel::RedmiGPro27U_2026)) == MonitorModel::RedmiGPro27U_2026);
    CHECK(ParseMonitorModel(MonitorModelKey(MonitorModel::RedmiGPro32U_2026)) == MonitorModel::RedmiGPro32U_2026);

    auto atmosLine = Ble::BackLightLine(1, 11);
    CHECK(atmosLine && *atmosLine == "ATMOS 1 11\n");
    CHECK(!Ble::BackLightLine(6, 0).has_value());
    CHECK(!Ble::BackLightLine(1, 12).has_value());

    auto atmosAck = Ble::Decode("{\"ok\":true,\"cmd\":\"ATMOS\"}");
    CHECK(atmosAck.has_value() && atmosAck->ok && atmosAck->command == Ble::Command::Atmos);

    auto decoded = Ble::Decode(
        "{\"ok\":true,\"cmd\":\"FULLSTATE\",\"productModel\":\"MiTV-MFFU1\",\"deviceCode\":\"beekeeper\","
        "\"marketName\":\"REDMI G Pro 27U\",\"modelId\":\"27u_2025\","
        "\"fpsCounterLegacy\":1,\"backLightMode\":5,\"backLightColor\":11,\"blackStretch\":2}");
    CHECK(decoded.has_value());
    CHECK(decoded->productModel && *decoded->productModel == "MiTV-MFFU1");
    CHECK(decoded->deviceCode && *decoded->deviceCode == "beekeeper");
    CHECK(decoded->modelId && *decoded->modelId == "27u_2025");
    CHECK(decoded->fpsCounterLegacy && *decoded->fpsCounterLegacy == 1);
    CHECK(decoded->backLightMode && *decoded->backLightMode == 5);
    CHECK(decoded->backLightColor && *decoded->backLightColor == 11);
    CHECK(decoded->blackStretch && *decoded->blackStretch == 2);
    MonitorState st{};
    Ble::ApplyResponseToState(*decoded, st);
    CHECK(st.fpsCounterLegacy == 1 && st.backLightMode == 5 && st.backLightColor == 11 && st.blackStretch == 2);
    return 0;
}

static int TestUpdateCore()
{
    using namespace GProUpdate;

    auto v1 = ParseSemVer("v1.2.1");
    CHECK(v1.valid && v1.major == 1 && v1.minor == 2 && v1.patch == 1 && v1.prerelease.empty());

    std::string sha(64, 'a');
    std::string body="GPRO1 1.2.2-usb.10 39 "+sha+" "+sha;
    auto preview=Preview("usb-1.2.2-usb.10",body);
    CHECK(preview.valid && preview.sha256==sha && IsNewerVersion("1.2.2-usb.2",preview.version));
    CHECK(!Preview("usb-1.2.2-usb.9",body).valid);
    CHECK(!Preview("usb-1.2.2-usb.10",body+"x").valid);
    CHECK(!Preview("usb-1.2.2-usb.10",body.substr(0,body.size()-1)).valid);
    CHECK(!Preview("usb-1.2.2-usb.10","GPRO1 ../x 39 "+sha+" "+sha).valid);
    auto vb1 = ParseSemVer("1.2.2-beta.1");
    CHECK(vb1.valid && vb1.major == 1 && vb1.minor == 2 && vb1.patch == 2 && vb1.prerelease == "beta.1");

    // Stable release > beta of same version; beta > previous stable
    CHECK(IsNewerVersion("1.2.1", "1.2.2"));
    CHECK(IsNewerVersion("1.2.2-beta.1", "1.2.2"));
    CHECK(!IsNewerVersion("1.2.2-beta.1", "1.2.1"));
    CHECK(!IsNewerVersion("1.2.2", "1.2.2"));
    CHECK(!IsNewerVersion("1.2.2", "1.2.2-beta.1"));
    CHECK(IsNewerVersion("1.2.2-beta.2", "1.2.2-beta.10"));
    CHECK(IsNewerVersion("1.2.2-beta.1", "1.2.2-rc.1"));
    CHECK(!IsNewerVersion("invalid", "1.2.2"));
    CHECK(!IsNewerVersion("1.2.1", "v1.2.1+build.1"));

    // Top-level JSON parsing must ignore nested author/assets "name" and "html_url"
    const char* sampleJson = R"json({
        "url": "https://api.github.com/repos/lingjiameng/MiMonitorTool/releases/1",
        "author": {
            "login": "lingjiameng",
            "html_url": "https://github.com/lingjiameng"
        },
        "tag_name": "v1.2.2",
        "name": "GProControl v1.2.2",
        "draft": false,
        "prerelease": false,
        "assets": [
            { "name": "GProControl.exe", "html_url": "https://example.com/asset" }
        ],
        "html_url": "https://github.com/lingjiameng/MiMonitorTool/releases/tag/v1.2.2"
    })json";

    auto rel = ParseGitHubReleaseJson(sampleJson);
    CHECK(rel.valid);
    CHECK(rel.tagName == "v1.2.2");
    CHECK(rel.version == "1.2.2");
    CHECK(rel.name == "GProControl v1.2.2");
    CHECK(rel.htmlUrl == "https://github.com/lingjiameng/MiMonitorTool/releases/tag/v1.2.2");
    CHECK(!rel.draft && !rel.prerelease);
    return 0;
}

int main()
{
    if (TestLatestWrite() != 0) return 1;
    if (TestMonitorMappings() != 0) return 1;
    if (TestPresetEngine() != 0) return 1;
    if (TestBleProtocol() != 0) return 1;
    if (TestVolumeAndPlacement() != 0) return 1;
    if (TestMonitorModelDetection() != 0) return 1;
    if (TestUpdateCore() != 0) return 1;
    std::cout << "ALL CORE TESTS PASSED (" << g_passed << " assertions)\n";
    return 0;
}
