import AppKit
import Foundation
import ServiceManagement

@MainActor
final class AppState: ObservableObject {
    @Published var monitor = MonitorState()
    @Published var online = false
    @Published var adbMissing = false
    @Published var configured = false
    @Published var mode: ConnectionMode = Config.connectionMode
    @Published var transportStatus: TransportStatus = .stopped

    @Published var detectedModel: MonitorModel = .auto
    @Published var effectiveModel: MonitorModel = .auto
    @Published var capabilities = MonitorCapabilities()
    @Published var monitorName = "小米显示器"
    @Published var detectedModelDetail = "自动识别中..."
    @Published var displayWidth = 0
    @Published var displayHeight = 0
    @Published var displayRefreshHz = 0

    @Published var presets: [PresetGroup] = []
    @Published var activePresetId: String = ""

    @Published var discoveredLan: [DiscoveredLanDevice] = []
    @Published var scanningLan = false
    @Published var discoveredAdb: [String] = []
    @Published var scanningAdb = false
    @Published var installingCompanion = false
    @Published var installStatus = ""

    @Published var updateStatus: UpdateCheckStatus = .idle
    @Published var latestVersion = ""
    @Published var updateUrl = UpdateChecker.releasesPageURL.absoluteString
    @Published var updateMessage = ""
    @Published var updateBannerVisible = false
    @Published var settingsOpenNonce = 0

    var currentVersion: String {
        if let v = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String, !v.isEmpty {
            return v
        }
        return "0.0.0"
    }

    private let lanClient = LanClient()
    private let bleClient = BleClient()
    private let presetStore = PresetStore()
    private let volumeInterceptor = VolumeKeyInterceptor()
    private var volumeAccelerator = VolumeStepAccelerator()
    private let hud = VolumeHUD()

    private var androidModelId = ""
    private var androidProductModel = ""
    private var androidMarketName = ""
    private var edidProductCode = ""
    private var edidFriendlyName = ""
    private var lastHostHdr: Bool?
    private var pollTimer: Timer?
    private var hdrTimer: Timer?
    private var volumeDebounceWork: DispatchWorkItem?
    private var backlightDebounceWork: DispatchWorkItem?
    private var paramDebounceWork: [String: DispatchWorkItem] = [:]
    private var jarsDeployed = false
    private var adbRefreshInFlight = false
    private var updateCheckInFlight = false

    init() {
        presetStore.load(from: Config.presetsFileURL())
        presets = presetStore.presets
        activePresetId = presetStore.activePresetId

        lanClient.onStatus = { [weak self] status in
            Task { @MainActor in self?.handleTransportStatus(status, isLan: true) }
        }
        lanClient.onState = { [weak self] resp in
            Task { @MainActor in self?.applyCompanionResponse(resp) }
        }

        bleClient.onStatus = { [weak self] status in
            Task { @MainActor in self?.handleTransportStatus(status, isLan: false) }
        }
        bleClient.onRememberPeripheral = { uuid in
            Config.blePeripheralUUID = uuid
        }
        bleClient.onState = { [weak self] resp in
            Task { @MainActor in self?.applyCompanionResponse(resp) }
        }

        volumeInterceptor.shouldCapture = { [weak self] in
            guard let self else { return false }
            return Config.volumeKeyMode != .off && self.online
        }
        volumeInterceptor.captureMode = { Config.volumeKeyMode }
        volumeInterceptor.onAction = { [weak self] action in
            Task { @MainActor in self?.handleVolumeKey(action) }
        }
        if Config.volumeKeyMode != .off {
            _ = volumeInterceptor.start()
        }

        pollHostDisplay()
        reconnect()

        let pt = Timer.scheduledTimer(withTimeInterval: 10, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.refresh(full: false) }
        }
        pt.tolerance = 2.0
        pollTimer = pt

        let ht = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.pollHostDisplay() }
        }
        ht.tolerance = 0.5
        hdrTimer = ht

        if Config.autoCheckUpdates {
            Task { @MainActor [weak self] in
                try? await Task.sleep(nanoseconds: 6_000_000_000)
                guard let self, Config.autoCheckUpdates else { return }
                self.checkForUpdates(manual: false)
            }
        }
    }

    var statusSummary: String {
        switch mode {
        case .lan: return transportStatus.label(isLan: true)
        case .bluetooth: return transportStatus.label(isLan: false)
        case .adb:
            if adbMissing { return "未找到 adb" }
            if !configured { return "未配置显示器 IP" }
            return online ? "ADB 已连接" : "ADB 未连接"
        }
    }

    var launchAtLogin: Bool {
        SMAppService.mainApp.status == .enabled
    }

    func setLaunchAtLogin(_ enabled: Bool) {
        do {
            if enabled { try SMAppService.mainApp.register() }
            else { try SMAppService.mainApp.unregister() }
            objectWillChange.send()
        } catch {}
    }

    @discardableResult
    func setVolumeKeyMode(_ newMode: VolumeKeyMode) -> Bool {
        if newMode != .off {
            let ok = volumeInterceptor.start()
            Config.volumeKeyMode = ok ? newMode : .off
            objectWillChange.send()
            return ok
        } else {
            volumeInterceptor.stop()
            Config.volumeKeyMode = .off
            objectWillChange.send()
            return true
        }
    }

    func reloadSettings() {
        updateResolvedModel()
        pollHostDisplay()
    }

    func reconnect() {
        lanClient.stop()
        bleClient.stop()
        mode = Config.connectionMode
        online = false
        adbMissing = false

        switch mode {
        case .lan:
            if let endpoint = Config.lanAddress, !Config.bleToken.isEmpty {
                configured = true
                lanClient.start(endpoint: endpoint, token: Config.bleToken)
            } else {
                configured = false
                transportStatus = .stopped
            }
        case .bluetooth:
            if !Config.bleToken.isEmpty {
                configured = true
                bleClient.start(token: Config.bleToken, preferredID: Config.blePeripheralUUID)
            } else {
                configured = false
                transportStatus = .stopped
            }
        case .adb:
            jarsDeployed = false
            configured = Config.adbAddress != nil
            if configured {
                refresh(full: true)
            } else {
                adbMissing = false
            }
        }
    }

    func refresh(full: Bool) {
        switch mode {
        case .lan:
            guard lanClient.status == .ready else { return }
            lanClient.send(full ? .fullState : .state) { [weak self] resp in
                Task { @MainActor in
                    if let resp, resp.ok { self?.applyCompanionResponse(resp) }
                }
            }
        case .bluetooth:
            guard bleClient.status == .ready else { return }
            bleClient.send(full ? .fullState : .state) { [weak self] resp in
                Task { @MainActor in
                    if let resp, resp.ok { self?.applyCompanionResponse(resp) }
                }
            }
        case .adb:
            guard configured, !adbRefreshInFlight else { return }
            adbRefreshInFlight = true
            let needDeploy = !jarsDeployed
            let baseState = monitor
            DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                guard Adb.binary() != nil else {
                    DispatchQueue.main.async {
                        guard let self else { return }
                        self.adbRefreshInFlight = false
                        if !self.adbMissing { self.adbMissing = true }
                        if self.online { self.online = false }
                    }
                    return
                }
                guard Adb.connect() else {
                    DispatchQueue.main.async {
                        guard let self else { return }
                        self.adbRefreshInFlight = false
                        if self.adbMissing { self.adbMissing = false }
                        if self.online { self.online = false }
                    }
                    return
                }
                let deployedOk = needDeploy ? Device.deployJars() : true
                let queried = Device.quickQueryAdb(merging: baseState)
                DispatchQueue.main.async {
                    guard let self else { return }
                    self.adbRefreshInFlight = false
                    if self.adbMissing { self.adbMissing = false }
                    if needDeploy && deployedOk { self.jarsDeployed = true }
                    if let queried {
                        if !self.online { self.online = true }
                        var next = queried.state
                        next.hostHdr = self.monitor.hostHdr
                        if self.volumeDebounceWork != nil { next.volume = self.monitor.volume }
                        if self.backlightDebounceWork != nil { next.backlight = self.monitor.backlight }
                        if self.monitor != next { self.monitor = next }
                        if !queried.marketName.isEmpty && queried.marketName != self.androidMarketName {
                            self.androidMarketName = queried.marketName
                            self.updateResolvedModel()
                        }
                    } else {
                        if self.online { self.online = false }
                    }
                }
            }
        }
    }

    private func handleTransportStatus(_ status: TransportStatus, isLan: Bool) {
        guard (isLan && mode == .lan) || (!isLan && mode == .bluetooth) else { return }
        if transportStatus != status { transportStatus = status }
        let nowOnline = (status == .ready)
        if online != nowOnline { online = nowOnline }
        if status == .ready {
            refresh(full: true)
        }
    }

    private func applyCompanionResponse(_ resp: CompanionProtocol.Response) {
        var next = monitor
        resp.apply(to: &next)
        next.hostHdr = monitor.hostHdr
        if volumeDebounceWork != nil { next.volume = monitor.volume }
        if backlightDebounceWork != nil { next.backlight = monitor.backlight }
        if monitor != next { monitor = next }

        var identityChanged = false
        if let pm = resp.productModel, !pm.isEmpty, pm != androidProductModel { androidProductModel = pm; identityChanged = true }
        if let mn = resp.marketName, !mn.isEmpty, mn != androidMarketName { androidMarketName = mn; identityChanged = true }
        if let mid = resp.modelId, !mid.isEmpty, mid != androidModelId { androidModelId = mid; identityChanged = true }
        if identityChanged { updateResolvedModel() }
    }

    private func updateResolvedModel() {
        let detected = MonitorModel.detect(
            reportedModelId: androidModelId,
            androidMarketName: androidMarketName,
            edidProductCode: edidProductCode,
            edidFriendlyName: edidFriendlyName
        )
        let overrideModel = Config.monitorModelOverride
        let effective = (overrideModel != .auto) ? overrideModel : detected

        if detectedModel != detected { detectedModel = detected }
        if effectiveModel != effective { effectiveModel = effective }
        let newCaps = effective.capabilities
        if capabilities != newCaps { capabilities = newCaps }

        let newName: String
        if overrideModel != .auto {
            newName = overrideModel.displayName
        } else if detected != .auto {
            newName = detected.displayName
        } else if !edidFriendlyName.isEmpty {
            newName = edidFriendlyName
        } else if !edidProductCode.isEmpty {
            newName = edidProductCode
        } else {
            newName = "小米显示器"
        }
        if monitorName != newName { monitorName = newName }

        var detail = detected != .auto ? detected.displayName : "未识别到已知机型（默认全功能）"
        var tags: [String] = []
        if !edidProductCode.isEmpty { tags.append("EDID: \(edidProductCode)") }
        if !androidProductModel.isEmpty { tags.append("设备: \(androidProductModel)") }
        if !tags.isEmpty { detail += "（\(tags.joined(separator: " · "))）" }
        if detectedModelDetail != detail { detectedModelDetail = detail }
    }

    func pollHostDisplay() {
        let snap = DisplayDetector.queryTargetDisplay()
        let edidChanged = (edidProductCode != snap.edidProductCode || edidFriendlyName != snap.friendlyName)
        edidProductCode = snap.edidProductCode
        edidFriendlyName = snap.friendlyName
        if displayWidth != snap.pixelWidth { displayWidth = snap.pixelWidth }
        if displayHeight != snap.pixelHeight { displayHeight = snap.pixelHeight }
        if displayRefreshHz != snap.refreshHz { displayRefreshHz = snap.refreshHz }
        if edidChanged { updateResolvedModel() }

        guard let hdr = snap.hdrEnabled else {
            lastHostHdr = nil
            return
        }
        let changed = (lastHostHdr != nil && lastHostHdr != hdr)
        lastHostHdr = hdr
        if monitor.hostHdr != hdr { monitor.hostHdr = hdr }

        if changed && online && !monitor.screenOff && Config.hdrAutoFollowPreset,
           let preset = presetStore.find(id: activePresetId) {
            let payload = preset.composePictureSlotPayload(isHdr: hdr)
            if !payload.isEmpty {
                applyPresetPayload(payload, presetName: preset.name, isHdr: hdr, showHud: true)
            }
        }
    }

    // MARK: - Controls

    private func sendCompanion(_ cmd: CompanionProtocol.Command, onReply: ((CompanionProtocol.Response?) -> Void)? = nil) {
        let handler: (CompanionProtocol.Response?) -> Void = { [weak self] resp in
            Task { @MainActor in
                if let resp, resp.ok { self?.applyCompanionResponse(resp) }
                onReply?(resp)
            }
        }
        switch mode {
        case .lan: lanClient.send(cmd, completion: handler)
        case .bluetooth: bleClient.send(cmd, completion: handler)
        case .adb: break
        }
    }

    func switchSource(_ id: Int) {
        monitor.source = id
        if mode == .adb {
            DispatchQueue.global(qos: .userInitiated).async { _ = Device.switchSourceAdb(id) }
        } else {
            sendCompanion(.source(id))
        }
    }

    func setBacklight(_ value: Int) {
        let v = max(1, min(100, value))
        monitor.backlight = v
        backlightDebounceWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.backlightDebounceWork = nil
            if self.mode == .adb {
                DispatchQueue.global(qos: .userInitiated).async { _ = Device.setBacklightAdb(v) }
            } else {
                self.sendCompanion(.backlight(v))
            }
        }
        backlightDebounceWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: work)
    }

    func setVolume(_ value: Int, showHud: Bool = false) {
        let v = max(0, min(100, value))
        monitor.volume = v
        if v > 0 { monitor.muted = false }
        if showHud {
            hud.show(title: "\(monitorName) · 音量", subtitle: "\(v)%", progress: Double(v) / 100.0, muted: false)
        }
        volumeDebounceWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.volumeDebounceWork = nil
            if self.mode == .adb {
                DispatchQueue.global(qos: .userInitiated).async { _ = Device.setVolumeAdb(v) }
            } else {
                self.sendCompanion(.volume(v))
            }
        }
        volumeDebounceWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: work)
    }

    func toggleMute(showHud: Bool = false) {
        monitor.muted.toggle()
        if showHud {
            hud.show(
                title: "\(monitorName) · 音量",
                subtitle: monitor.muted ? "已静音" : "\(monitor.volume)%",
                progress: Double(monitor.volume) / 100.0,
                muted: monitor.muted
            )
        }
        if mode == .adb {
            DispatchQueue.global(qos: .userInitiated).async { _ = Device.toggleMuteAdb() }
        } else {
            sendCompanion(.mute)
        }
    }

    private func handleVolumeKey(_ action: VolumeKeyAction) {
        switch action.key {
        case .mute:
            volumeAccelerator.reset()
            toggleMute(showHud: true)
        case .up:
            let step = volumeAccelerator.nextStep(direction: 1, isRepeat: action.isRepeat)
            setVolume(monitor.volume + step, showHud: true)
        case .down:
            let step = volumeAccelerator.nextStep(direction: -1, isRepeat: action.isRepeat)
            setVolume(monitor.volume - step, showHud: true)
        }
    }

    func setParam(_ key: String, value: Int) {
        switch key {
        case "picture_mode": monitor.pictureMode = value
        case "local_dimming": monitor.localDimming = value
        case "color_temp": monitor.colorTemp = value
        case "gamut": monitor.gamut = value
        case "response_time": monitor.responseTime = value
        case "memc": monitor.memc = value
        case "hdr_tone_mapping": monitor.hdrToneMapping = value
        case "light_sensor": monitor.lightSensor = value
        case "dynamic_definition": monitor.dynamicDefinition = value
        case "black_level": monitor.blackLevel = value
        case "contrast": monitor.contrast = value
        case "saturation": monitor.saturation = value
        case "hue": monitor.hue = value
        case "sharpness": monitor.sharpness = value
        case "freesync": monitor.freesync = value
        case "mode_320": monitor.mode320 = value
        case "crosshair": monitor.crosshair = value
        case "dynamic_crosshair": monitor.dynamicCrosshair = value
        case "sniper_scope": monitor.sniperScope = value
        case "sniper_night": monitor.sniperNight = value
        case "fps_counter": monitor.fpsCounter = value
        case "fps_counter_legacy": monitor.fpsCounterLegacy = value
        case "stopwatch": monitor.stopwatch = value
        case "game_timer": monitor.gameTimer = value
        case "black_stretch": monitor.blackStretch = value
        case "sound_output": monitor.soundOutput = value
        default: break
        }

        let debouncedKeys: Set<String> = ["black_level", "contrast", "saturation", "hue", "sharpness"]
        let dispatchSend: () -> Void = { [weak self] in
            guard let self else { return }
            if self.mode == .adb {
                DispatchQueue.global(qos: .userInitiated).async { _ = Device.setParamAdb(key, value: value) }
            } else {
                self.sendCompanion(.set(key, value))
            }
        }
        if debouncedKeys.contains(key) {
            paramDebounceWork[key]?.cancel()
            let work = DispatchWorkItem(block: dispatchSend)
            paramDebounceWork[key] = work
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: work)
        } else {
            dispatchSend()
        }
    }

    func setColorGains(r: Int, g: Int, b: Int) {
        monitor.colorTemp = 3
        monitor.redGain = r
        monitor.greenGain = g
        monitor.blueGain = b
        if mode != .adb {
            paramDebounceWork["color_gains"]?.cancel()
            let work = DispatchWorkItem { [weak self] in
                self?.sendCompanion(.colorGains(r, g, b))
            }
            paramDebounceWork["color_gains"] = work
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: work)
        }
    }

    func setScreenLight(mode lm: Int, brightness: Int, temp: Int, color: Int) {
        monitor.lightMode = lm
        monitor.lightBrightness = brightness
        monitor.lightTemp = temp
        monitor.lightColor = color
        if mode != .adb {
            paramDebounceWork["screen_light"]?.cancel()
            let work = DispatchWorkItem { [weak self] in
                self?.sendCompanion(.light(lm, brightness, temp, color))
            }
            paramDebounceWork["screen_light"] = work
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: work)
        }
    }

    func setBackLight(mode blm: Int, color: Int) {
        let m = max(0, min(5, blm))
        let c = max(0, min(11, color))
        monitor.backLightMode = m
        monitor.backLightColor = c
        if mode == .adb {
            DispatchQueue.global(qos: .userInitiated).async { _ = Device.setBackLightAdb(mode: m, color: c) }
        } else {
            sendCompanion(.atmos(m, c))
        }
    }

    func sendRemoteKey(_ keycode: String) {
        if mode == .adb {
            DispatchQueue.global(qos: .userInitiated).async { _ = Device.sendKeyAdb(keycode) }
        } else {
            sendCompanion(.key(keycode))
        }
    }

    func resetPictureMode() {
        if mode != .adb {
            sendCompanion(.resetPic) { [weak self] _ in
                self?.refresh(full: true)
            }
        }
    }

    // MARK: - Presets

    func applyPreset(id: String) {
        guard let preset = presetStore.find(id: id) else { return }
        presetStore.activePresetId = id
        activePresetId = id
        presetStore.save(to: Config.presetsFileURL())

        let isHdr = monitor.effectiveHdr
        let payload = preset.composePayload(isHdr: isHdr)
        applyPresetPayload(payload, presetName: preset.name, isHdr: isHdr, showHud: true)
    }

    private func applyPresetPayload(_ payload: [String: Int], presetName: String, isHdr: Bool, showHud: Bool) {
        guard !payload.isEmpty else { return }
        if mode == .adb {
            DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                for (k, v) in payload { _ = Device.setParamAdb(k, value: v) }
                DispatchQueue.main.async { self?.refresh(full: true) }
            }
        } else if let json = PresetStore.encodePayloadJson(payload) {
            sendCompanion(.preset(json)) { [weak self] _ in
                self?.refresh(full: true)
            }
        }
        if showHud {
            hud.show(title: "已应用预设：\(presetName)", subtitle: isHdr ? "HDR" : "SDR")
        }
    }

    func captureCurrentAsPreset(name: String) {
        _ = presetStore.captureNew(name: name, from: monitor)
        presets = presetStore.presets
        activePresetId = presetStore.activePresetId
        presetStore.save(to: Config.presetsFileURL())
    }

    func deletePreset(id: String) {
        presetStore.delete(id: id)
        presets = presetStore.presets
        activePresetId = presetStore.activePresetId
        presetStore.save(to: Config.presetsFileURL())
    }

    // MARK: - Discovery & One-Click Companion APK Install

    func discoverLanDevices() {
        guard !scanningLan else { return }
        scanningLan = true
        LanClient.discover { [weak self] devices in
            self?.scanningLan = false
            self?.discoveredLan = devices
        }
    }

    func scanAdbDevices(onFoundFirst: ((String?) -> Void)? = nil) {
        guard !scanningAdb else { return }
        scanningAdb = true
        installStatus = "正在扫描局域网内开放 ADB (5555) 的显示器..."
        LanClient.scanAdbDevices { [weak self] devices in
            guard let self else { return }
            self.scanningAdb = false
            self.discoveredAdb = devices
            if devices.isEmpty {
                self.installStatus = "未扫描到开放 ADB (5555) 的设备，请确认显示器已开启「网络 ADB 调试」且与 Mac 在同一局域网。"
            } else {
                self.installStatus = "扫描到 \(devices.count) 台开放 ADB 的设备，可点击下方地址选择。"
            }
            onFoundFirst?(devices.first)
        }
    }

    func installCompanionApp(adbAddress raw: String) {
        guard !installingCompanion else { return }
        guard let normalizedAdb = Config.normalizeAdb(raw) else {
            installStatus = "请输入有效的显示器 IP 地址"
            return
        }
        let hostOnly = String(normalizedAdb.split(separator: ":").first ?? "")
        let token = (Config.bleToken.isEmpty || Config.bleToken == "GProControlBLE") ? Device.generateRandomToken() : Config.bleToken
        installingCompanion = true
        installStatus = "正在准备安装..."

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let result = Device.installCompanionApp(adbAddress: normalizedAdb, token: token) { step in
                DispatchQueue.main.async { self?.installStatus = step }
            }
            DispatchQueue.main.async {
                guard let self else { return }
                self.installingCompanion = false
                switch result {
                case .success:
                    guard Config.saveToken(token) else {
                        self.installStatus = "配对已写入显示器，本机钥匙串保存失败"
                        return
                    }
                    Config.adbAddress = normalizedAdb
                    if let lanEp = Config.normalizeLan(hostOnly) {
                        Config.lanAddress = lanEp
                    }
                    Config.connectionMode = .lan
                    self.installStatus = "安装成功！配对码已写入，正在局域网连接..."
                    self.reconnect()
                case .failure(let err):
                    self.installStatus = err.localizedDescription
                }
            }
        }
    }

    func checkForUpdates(manual: Bool) {
        guard !updateCheckInFlight else { return }
        updateCheckInFlight = true
        updateStatus = .checking
        updateMessage = "正在检查更新..."

        let current = currentVersion
        Task { @MainActor [weak self] in
            let result = await UpdateChecker.fetchLatestRelease(currentVersion: current)
            guard let self else { return }
            self.updateCheckInFlight = false
            switch result {
            case .failure(let err):
                if manual {
                    self.updateStatus = .failed
                    self.updateMessage = err.localizedDescription
                } else {
                    self.updateStatus = .idle
                    self.updateMessage = ""
                }
            case .success(let release):
                if !release.draft && !release.prerelease &&
                    SemVer.isNewer(current: current, candidate: release.version) {
                    self.updateStatus = .available
                    self.latestVersion = release.version
                    self.updateUrl = release.htmlUrl
                    self.updateMessage = "发现新版本 v\(release.version)"
                    self.updateBannerVisible = manual || (Config.ignoredUpdateVersion != release.version)
                } else {
                    self.updateStatus = .upToDate
                    self.latestVersion = release.version
                    self.updateUrl = UpdateChecker.releasesPageURL.absoluteString
                    self.updateMessage = "当前已是最新版本"
                    self.updateBannerVisible = false
                }
            }
        }
    }

    func ignoreAvailableUpdate() {
        if !latestVersion.isEmpty {
            Config.ignoredUpdateVersion = latestVersion
        }
        updateBannerVisible = false
    }

    func openUpdateReleasePage() {
        let target = URL(string: updateUrl) ?? UpdateChecker.releasesPageURL
        NSWorkspace.shared.open(target)
    }
}
