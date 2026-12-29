import SwiftUI

struct SettingsView: View {
    @ObservedObject var state: AppState
    let onClose: () -> Void

    @State private var selectedTab = 0
    @State private var mode: ConnectionMode = Config.connectionMode
    @State private var lanAddress: String = Config.lanAddress ?? ""
    @State private var token: String = Config.bleToken
    @State private var adbAddress: String = Config.adbAddress ?? ""
    @State private var installIp: String = ""
    @State private var modelOverride: MonitorModel = Config.monitorModelOverride
    @State private var errorMsg: String = ""
    @State private var newPresetName: String = ""

    var body: some View {
        VStack(spacing: 12) {
            Picker("", selection: $selectedTab) {
                Text("连接设置").tag(0)
                Text("系统与机型").tag(1)
                Text("预设管理").tag(2)
            }
            .pickerStyle(.segmented)
            .labelsHidden()

            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    switch selectedTab {
                    case 0: connectionTab
                    case 1: systemTab
                    default: presetsTab
                    }
                }
                .padding(.vertical, 4)
            }

            if !errorMsg.isEmpty {
                Text(errorMsg)
                    .font(.system(size: 12))
                    .foregroundStyle(.red)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }

            HStack {
                Spacer()
                Button("关闭") { onClose() }
                if selectedTab == 0 {
                    Button("保存并重连") { saveConnection() }
                        .keyboardShortcut(.defaultAction)
                }
            }
        }
        .padding(16)
        .frame(width: 480, height: 540)
        .onAppear { syncFromConfig() }
        .onChange(of: state.settingsOpenNonce) { _ in syncFromConfig() }
    }

    private func syncFromConfig() {
        mode = Config.connectionMode
        lanAddress = Config.lanAddress ?? ""
        token = Config.bleToken
        adbAddress = Config.adbAddress ?? ""
        modelOverride = Config.monitorModelOverride
        let seed = !adbAddress.isEmpty ? adbAddress : lanAddress
        installIp = String(seed.split(separator: ":").first ?? "")
    }

    private var connectionTab: some View {
        VStack(alignment: .leading, spacing: 12) {
            Picker("连接方式", selection: $mode) {
                ForEach(ConnectionMode.allCases) { m in
                    Text(m.label).tag(m)
                }
            }

            if mode == .lan {
                HStack {
                    TextField("显示器局域网 IP（如 192.168.1.100）", text: $lanAddress)
                        .textFieldStyle(.roundedBorder)
                    Button(state.scanningLan ? "搜索中..." : "自动发现") {
                        state.discoverLanDevices()
                    }
                    .disabled(state.scanningLan)
                }
                if !state.discoveredLan.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        ForEach(state.discoveredLan) { dev in
                            Button("选择 \(dev.model)（\(dev.endpoint)）") {
                                lanAddress = dev.endpoint
                                installIp = dev.ip
                            }
                            .buttonStyle(.link)
                        }
                    }
                }
            }

            if mode == .lan || mode == .bluetooth {
                VStack(alignment: .leading, spacing: 4) {
                    Text("伴侣 App 配对 Token").font(.system(size: 12, weight: .medium))
                    SecureField("在显示器伴侣 App 首页查看或由下方一键安装自动同步", text: $token)
                        .textFieldStyle(.roundedBorder)
                }

                GroupBox("首次使用 / 升级：通过 ADB 一键安装显示器伴侣 App") {
                    VStack(alignment: .leading, spacing: 8) {
                        Text("已内置官方 ADB，无需额外安装。在显示器「设置 → 关于 → 连续点击产品型号」开启开发者模式并打开「网络 ADB 调试」后，扫描或填入显示器 IP 点击一键安装即可。")
                            .font(.system(size: 11))
                            .foregroundStyle(.secondary)
                        HStack {
                            TextField("显示器 IP（如 192.168.1.100）", text: $installIp)
                                .textFieldStyle(.roundedBorder)
                            Button(state.scanningAdb ? "扫描中..." : "扫描 ADB") {
                                state.scanAdbDevices { first in
                                    if let first, installIp.trimmingCharacters(in: .whitespaces).isEmpty {
                                        installIp = String(first.split(separator: ":").first ?? "")
                                    }
                                }
                            }
                            .disabled(state.scanningAdb || state.installingCompanion)
                            Button(state.installingCompanion ? "安装中..." : "一键安装 App") {
                                state.installCompanionApp(adbAddress: installIp)
                            }
                            .disabled(state.installingCompanion || installIp.trimmingCharacters(in: .whitespaces).isEmpty)
                        }
                        if !state.discoveredAdb.isEmpty {
                            VStack(alignment: .leading, spacing: 4) {
                                ForEach(state.discoveredAdb, id: \.self) { addr in
                                    Button("选择 \(addr)") {
                                        installIp = String(addr.split(separator: ":").first ?? "")
                                    }
                                    .buttonStyle(.link)
                                    .font(.system(size: 11))
                                }
                            }
                        }
                        if !state.installStatus.isEmpty {
                            Text(state.installStatus)
                                .font(.system(size: 11))
                                .foregroundStyle(.secondary)
                        }
                    }
                    .padding(6)
                }
            }

            if mode == .adb {
                HStack {
                    TextField("显示器无线 ADB 地址（如 192.168.1.100:5555）", text: $adbAddress)
                        .textFieldStyle(.roundedBorder)
                    Button(state.scanningAdb ? "扫描中..." : "扫描局域网") {
                        state.scanAdbDevices { first in
                            if let first, adbAddress.trimmingCharacters(in: .whitespaces).isEmpty {
                                adbAddress = first
                            }
                        }
                    }
                    .disabled(state.scanningAdb)
                }
                if !state.discoveredAdb.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        ForEach(state.discoveredAdb, id: \.self) { addr in
                            Button("选择 \(addr)") {
                                adbAddress = addr
                            }
                            .buttonStyle(.link)
                        }
                    }
                }
            }
        }
    }

    private var systemTab: some View {
        VStack(alignment: .leading, spacing: 12) {
            VStack(alignment: .leading, spacing: 6) {
                Picker("显示器型号", selection: $modelOverride) {
                    ForEach(MonitorModel.allCases) { m in
                        Text(m.pickerLabel).tag(m)
                    }
                }
                .onChange(of: modelOverride) { newValue in
                    Config.monitorModelOverride = newValue
                    state.reloadSettings()
                }
                Text("当前自动识别：\(state.detectedModelDetail)")
                    .font(.system(size: 11))
                    .foregroundStyle(.secondary)
            }

            Divider()

            Toggle("macOS 外接屏切换 SDR / HDR 时自动应用当前预设对应槽位", isOn: Binding(
                get: { Config.hdrAutoFollowPreset },
                set: { Config.hdrAutoFollowPreset = $0; state.objectWillChange.send() }
            ))

            Picker("键盘音量键控制模式", selection: Binding(
                get: { Config.volumeKeyMode },
                set: { mode in
                    if !state.setVolumeKeyMode(mode) && mode != .off {
                        errorMsg = "请在「系统设置 → 隐私与安全性 → 辅助功能」中授权 GProControl。"
                    } else {
                        errorMsg = ""
                    }
                }
            )) {
                ForEach(VolumeKeyMode.allCases) { m in
                    Text(m.displayName).tag(m)
                }
            }

            Toggle("登录时自动启动 GProControl", isOn: Binding(
                get: { state.launchAtLogin },
                set: { state.setLaunchAtLogin($0) }
            ))

            Toggle("启动时自动检查新版本（仅正式版）", isOn: Binding(
                get: { Config.autoCheckUpdates },
                set: { Config.autoCheckUpdates = $0; state.objectWillChange.send() }
            ))

            Divider()

            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 8) {
                    Text("当前版本 v\(state.currentVersion)")
                        .font(.system(size: 13))
                    Spacer()
                    if state.updateStatus == .available {
                        Button("前往下载") {
                            state.openUpdateReleasePage()
                        }
                    }
                    Button(state.updateStatus == .checking ? "检查中…" : "检查更新") {
                        state.checkForUpdates(manual: true)
                    }
                    .disabled(state.updateStatus == .checking)
                }
                if !state.updateMessage.isEmpty {
                    Text(state.updateMessage)
                        .font(.system(size: 11))
                        .foregroundStyle(state.updateStatus == .failed ? .red : .secondary)
                }
            }
        }
    }

    private var presetsTab: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                TextField("新预设名称（如 夜间编码）", text: $newPresetName)
                    .textFieldStyle(.roundedBorder)
                Button("+ 保存当前状态") {
                    state.captureCurrentAsPreset(name: newPresetName.trimmingCharacters(in: .whitespaces))
                    newPresetName = ""
                }
                .disabled(!state.online)
            }

            ForEach(state.presets) { preset in
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(preset.name).font(.system(size: 13, weight: .medium))
                        Text("SDR \(preset.sdr.count) 项 · HDR \(preset.hdr.count) 项 · 公共 \(preset.shared.count) 项")
                            .font(.system(size: 11))
                            .foregroundStyle(.secondary)
                    }
                    Spacer()
                    Button("应用") { state.applyPreset(id: preset.id) }
                        .disabled(!state.online)
                    if !["office", "fps", "cinema", "night"].contains(preset.id) {
                        Button("删除", role: .destructive) { state.deletePreset(id: preset.id) }
                    }
                }
                .padding(.vertical, 4)
            }
        }
    }

    private func saveConnection() {
        errorMsg = ""
        switch mode {
        case .lan:
            guard let ep = Config.normalizeLan(lanAddress) else {
                errorMsg = "请输入有效的局域网 IPv4 地址（端口默认 27892）。"
                return
            }
            guard CompanionProtocol.Command.auth(token).encodeLine() != nil else {
                errorMsg = "Token 需为 1–113 字节且不含控制字符。"
                return
            }
            Config.lanAddress = ep
            guard Config.saveToken(token) else {
                errorMsg = "无法保存配对码，请检查钥匙串权限或重置旧默认码"
                return
            }
            Config.connectionMode = .lan
        case .bluetooth:
            guard CompanionProtocol.Command.auth(token).encodeLine() != nil else {
                errorMsg = "Token 需为 1–113 字节且不含控制字符。"
                return
            }
            guard Config.saveToken(token) else {
                errorMsg = "无法保存配对码，请检查钥匙串权限或重置旧默认码"
                return
            }
            Config.connectionMode = .bluetooth
        case .adb:
            guard let ep = Config.normalizeAdb(adbAddress) else {
                errorMsg = "请输入有效的 IPv4 地址，端口 1–65535。"
                return
            }
            Config.adbAddress = ep
            Config.connectionMode = .adb
        }
        state.reconnect()
        onClose()
    }
}
