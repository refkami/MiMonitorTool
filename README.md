# GProControl — Redmi G Pro 显示器桌面控制中心（Windows / macOS）

> [usb.3 候选版验收与诊断](docs/usb3-validation.md)

> [Windows 和电视测试版更新及首次切换说明](docs/preview-updates.md)

> 本分支集成了 [27U 机身麦克风](docs/microphone.md)，自检和传输测试免驱动，Windows x64 测试安装包内可选免费 USBip 组件作为系统输入，无需 VB-CABLE，尚未完成真机验收。下面的下载链接及实测记录属于上游。修订内容、离线测试和设备验收见 [修订说明](docs/repair.md)。仅在可信内网使用，控制码随控制连接明文传输，麦克风独立认证。见 [性能测试与验收](docs/performance.md)。

专为 **Redmi G Pro 智能显示器系列**（32U / 27U）打造的原生桌面控制台：**Windows 11 托盘面板 + macOS 菜单栏应用 + 显示器端伴侣 App**。不用摸显示器背后的摇杆或找遥控器，直接在电脑上调节亮度、音量、信号源、分区控光、320Hz / FreeSync、游戏准星、底部屏幕灯，并支持 **一键切换画质预设组 + 系统 HDR 联动**。

<p align="center">
  <img src="docs/images/windows-main.png" alt="GProControl Windows 主界面（快捷与预设）" width="380" />
</p>

<details>
<summary><b>点击展开更多界面截图（画面调节 / 游戏辅助 / 灯效与遥控）</b></summary>

<br />

| 画面调节 | 游戏辅助 | 灯效与遥控 |
| :---: | :---: | :---: |
| <img src="docs/images/windows-picture.png" alt="画面页" width="260" /> | <img src="docs/images/windows-game.png" alt="游戏页" width="260" /> | <img src="docs/images/windows-light-remote.png" alt="灯效与遥控页" width="260" /> |

</details>

---

## 兼容性与实测状态

### 1. 支持的显示器型号

支持基于 **EDID 产品码 + 设备信息自动识别**，也可在「设置 → 系统与机型」中 **手动指定型号**：

| 显示器型号 | EDID 特征码 | 适配特性 | 测试状态 |
| --- | --- | --- | --- |
| **Redmi G Pro 32U (2026 款)** | `XMI300A` | 全功能支持（含 USB-C、HDMI eARC、1152 分区控光、320Hz 双模、屏幕灯） | ✅ **Windows 端已完全实测** |
| **Redmi G Pro 27U (2026 款)** | `XMI3009` | 与 32U 主板与命令集同源，全功能支持 | 🔶 理论完全兼容，欢迎实机反馈 |
| **Redmi G Pro 27U (2025 款)** | `XMI27B3` | 专属背部氛围灯（6 模式含屏幕同色 + 12 色预设）、FPS 帧率开关；自动隐藏无硬件的 USB-C / eARC / 定时器 / 秒表 / 动态清晰度 | ✅ **Windows 端已完全实测** |

### 2. 系统支持说明
- **Windows（Win10 1809+ / Win11 x64）**：配合 Redmi G Pro 32U 与 27U (2025 款) 已完成全链路实测；安装包**已内置官方 `adb`**，无需额外配置环境。
- **macOS（macOS 13+ Apple Silicon）**：已通过 CI 编译与核心单测，安装包同样**已内置官方 `adb`**，欢迎 Mac 用户实机反馈；功能与 Windows 端基本对齐，仅缺少**主动开关系统 HDR**（macOS 暂不开放系统 HDR 开关 API，支持检测外接屏 HDR 状态自动跟随预设槽位）。

---

## 快速上手（小白 3 步搞定）

> 推荐使用 **局域网直连模式**：响应最快（毫秒级）、无需电脑带蓝牙，也无需命令行操作。

### 第 1 步：下载并打开桌面客户端
前往 [GitHub Releases](https://github.com/lingjiameng/MiMonitorTool/releases) 下载最新版本：
- **Windows**：下载 `GProControl-*-Windows-x64-Setup.exe` 安装（或解压便携版 `GProControl-*-Windows-x64.zip` 运行 `GProControl.exe`）。
- **macOS**：下载 `GProControl-*-macOS-arm64.dmg` 打开后将 `GProControl.app` 拖入「应用程序」并启动（首次打开若提示无法验证开发者，右键点「打开」放行一次即可；后续升级因签名固定无需重新授权权限）。

启动后，Windows 右下角任务栏 / macOS 顶部菜单栏会出现显示器图标（自动显示识别到的显示器型号与连接状态）。

### 第 2 步：在显示器开启一次「网络 ADB 调试」
使用显示器遥控器打开显示器设置 → **关于** → 连续点击 **「产品型号」** 开启开发者模式 → 在「账号与安全 / 开发者选项」中打开 **网络 ADB 调试**（仅首次一键安装或升级伴侣 App 时需要，装完后可随时关闭 ADB）。

### 第 3 步：一键安装伴侣 App 并自动连接
1. 点击托盘 / 菜单栏图标 → 点击 **「设置与预设...」**。
2. 「连接方式」保持默认 **「局域网直连（推荐）」**。
3. 在 **「通过 ADB 一键安装显示器伴侣 App」** 区域点击 **「扫描 ADB」**（或手动输入显示器 IP，如 `192.168.1.100`），点击 **「一键安装 App」**（安装包已内置官方 `adb`，无需手动安装 `platform-tools`，任意连接模式下均可直接执行）。
4. 桌面端安装 APK，申请蓝牙和通知权限，添加后台白名单，写入配对码并检查应用启动回执。显示器服务自行部署 APK 内的硬件组件。首次配对自动生成随机码，重装保留原有连接开关。

安装完成后即可畅快使用！以后电脑和显示器开机都会自动重连。

---

## 三种连接模式（独立并列，按需选择）

在「设置与预设 → 连接设置」中可随时切换三种完全独立的模式：

| 连接模式 | 适合人群 | 特点 |
| --- | --- | --- |
| **局域网直连（推荐）** | 电脑和显示器在同一路由器 / 局域网下 | 速度最快、滑条跟手，**不需要电脑有蓝牙**，支持 UDP 一键自动发现显示器 |
| **蓝牙直连（BLE）** | 显示器不连 Wi-Fi / 跨网段使用 | 低功耗蓝牙直连，显示器断网也能控制全部功能 |
| **纯 ADB 模式** | 不想在显示器上安装任何 App | 直接走显示器 5555 端口控制，支持局域网扫描发现 |

> **安全说明**：显示器端伴侣 App 采用横屏双栏 TV 界面（支持遥控器高对比度焦点导航），首次启动生成 **10 位随机安全 Token**，支持随时重置 Token 或分别开关局域网 / 蓝牙服务。

---

## 核心功能一览

### 1. 画质预设组 + 系统 HDR 联动
- **一键切换场景**：面板首页直接展示预设卡片（内置 `日常办公`、`FPS 竞技`、`HDR 影院`、`夜间护眼`），Windows 端支持托盘右键快速切换与全局快捷键（`Ctrl+Alt+1..4`、`Ctrl+Alt+P` 循环切换）。
- **联动电脑系统 HDR**：Windows 端每个预设可单独设置「切换时联动系统 HDR」（`保持不变` / `自动开启` / `自动关闭`），**仅针对目标红米显示器切换，不影响多屏副屏**，系统状态已一致时零等待跳过；macOS 端支持检测外接屏 HDR 状态自动跟随预设槽位。
- **SDR / HDR 双槽位隔离与差量更新**：每个预设独立保存 SDR 与 HDR 两套画质参数，应用时自动对比当前显示器状态跳过未改动项，避免重复写入与闪屏。
- **一键快照与还原**：随时将当前显示器参数存为新预设，或一键还原套用预设前的状态。

### 2. 完整硬件参数控制
- **快捷页**：预设组卡片、亮度与音量滑条、一键静音、快速刷新。
- **画面页**：画面模式（标准 / 游戏 / 电影）、精密控光（关 / 低 / 中 / 高）、色温（含自定义 RGB 三色增益）、色域、灰阶响应时间、运动补偿（MEMC）、HDR 色调映射、自动光感、动态清晰度、黑色级别 / 对比度 / 饱和度 / 色调 / 锐度、恢复模式默认。
- **游戏页**：320Hz 竞技模式、FreeSync Pro、游戏准星、动态准星、狙击镜与夜视、FPS 计数器、秒表、游戏定时器。
- **灯效与遥控**：屏幕灯（底部炫彩灯：照明 / 氛围 / 纯色 / 循环 / 关 + 亮度 / 色温 / 颜色）、信号源切换（DP / HDMI 1 / HDMI 2 / USB-C）、声音输出（扬声器 / HDMI eARC / 耳机孔）、**独立可拖动置顶遥控器弹窗**。
- **系统增强**：接管键盘音量键直控显示器音量（Windows 按住 `Alt` / macOS 按住 `Option` 临时调系统音量）、开机自启、Windows 分辨率/DPI 切换自适应不位移、悬浮提示 HUD。

---

## 常见问题（FAQ）

<details>
<summary><b>Q1：一键安装伴侣 App 时提示无法连接 ADB？</b></summary>

1. 请确认电脑与显示器连接在同一个局域网（同一路由器下）。
2. 请确认显示器已通过「设置 → 关于 → 连续点击产品型号」开启开发者模式，并打开「网络 ADB 调试」；首次连接时显示器屏幕会弹出授权框，请用遥控器勾选「始终允许」并确认。
3. v1.1.1 及以上版本安装包已内置官方 `adb`，若仍提示未找到 `adb`，请确认便携版解压完整（`Assets` 目录完整未被杀毒软件误删）。
</details>

<details>
<summary><b>Q2：只用局域网直连，可以关掉显示器的蓝牙广播吗？</b></summary>

可以。在显示器上打开 **GProControl 伴侣服务**，用遥控器选中并关闭 **「蓝牙控制」** 即可，仅保留局域网控制服务。
</details>

<details>
<summary><b>Q3：自动识别型号不对，或手里是其他红米型号怎么办？</b></summary>

进入「设置与预设 → 联动与系统（macOS 为 系统与机型）」，在顶部的 **「显示器型号」** 下拉框中可随时手动指定型号；同时下方会显示当前读取到的 EDID 与设备码，欢迎把新机型的 EDID 码反馈到 Issue 以便加入自动识别表。
</details>

<details>
<summary><b>Q4：macOS 首次打开提示“无法验证开发者”？</b></summary>

由于 macOS 版采用免费持久自签名证书（未经 Apple 付费公证），首次打开时请右键点击 `GProControl.app` 选择「打开」（或在「系统设置 → 隐私与安全性」点击「仍要打开」）。放行一次后即可正常使用，且因签名证书固定，后续升级版本不会丢失蓝牙与辅助功能权限。
</details>

---

## 开发者构建指南

<details>
<summary>点击展开目录结构与本地编译步骤</summary>

### 目录结构
```text
MiMonitorTool/
├─ Assets/                         # 设备端运行 JAR
├─ docs/images/                    # README 界面截图
├─ android/                        # 显示器端伴侣 APK（纯 Java，零第三方依赖）
│  ├─ src/com/gprocontrol/ble/     # BleControlService / LanControlServer / MonitorController / TvServiceBridge
│  ├─ build-apk.sh                 # Android SDK CLI 构建与签名脚本
│  └─ install-apk.sh               # 可选命令行 ADB 安装脚本
├─ windows/                        # Windows 原生 C++/WinRT + WinUI 3 应用
│  ├─ GProControl.vcxproj          # Visual Studio 2022 / WinUI 3 自包含工程
│  ├─ MonitorTypes.h               # 硬件映射、多机型 EDID 识别与能力表
│  ├─ PresetEngine.h/.cpp          # 跨平台预设组引擎（SDR/HDR 双槽位 + 系统 HDR 联动）
│  ├─ BleProtocolCore.h/.cpp       # 统一指令协议编解码（局域网 & 蓝牙共用）
│  ├─ LanClient.h/.cpp             # 局域网 TCP 客户端与 UDP 自动发现
│  ├─ BleClient.h/.cpp             # Windows BLE GATT 客户端
│  ├─ Adb.h/.cpp & Device.h/.cpp   # ADB 执行器、硬件控制与一键部署伴侣 App
│  ├─ HdrMonitor.h/.cpp            # DXGI HDR 状态检测 + DisplayConfig 单屏 HDR 切换
│  ├─ MainWindow.h/.cpp            # Win11 托盘弹出面板（自适应分辨率/DPI 切换）
│  ├─ RemoteWindow.h/.cpp          # 独立可拖动置顶遥控器弹窗
│  ├─ SettingsWindow.h/.cpp        # 连接设置 / 预设组管理 / 系统与机型窗口
│  ├─ OverlayHud.h/.cpp            # Acrylic 悬浮提示
│  ├─ TrayHost.cpp & App.cpp       # 双进程托盘宿主与 WinUI 渲染进程 IPC
│  └─ tests/CoreTests.cpp          # 核心映射、机型识别、预设组与协议单元测试
├─ macos/                          # macOS 原生 SwiftUI 菜单栏应用（macOS 13+ arm64）
│  ├─ Sources/Core/                # MonitorTypes / Config / Protocol / PresetEngine / LanClient / BleClient / Adb / Device
│  ├─ Sources/App/                 # GProControlApp / AppState / DisplayDetector / PanelContent / SettingsView / RemotePanel / VolumeHUD
│  ├─ Tests/main.swift             # macOS Core Swift 单元测试
│  └─ build.sh & test.sh           # 纯 swiftc CLI 编译与测试脚本
└─ .github/workflows/              # Windows + macOS + Android 三端自动编译与联合发布 CI
```

### 1. 构建显示器端伴侣 APK（Linux / macOS）
```bash
./android/build-apk.sh
# 产物：android/build/GProControlBLE.apk
```

### 2. 构建 Windows 客户端（Windows 10/11 x64）
```powershell
cd windows
.\build.ps1
.\package.ps1
```

### 3. 构建与测试 macOS 客户端（macOS 13+ Apple Silicon）
```bash
./macos/test.sh
./macos/build.sh
# 产物：macos/build/GProControl.app
```

### 4. 运行 C++ 核心单元测试
```bash
g++ -std=c++17 -O2 -Wall -Wextra \
  windows/tests/CoreTests.cpp windows/PresetEngine.cpp \
  windows/BleProtocolCore.cpp windows/VolumeSyncQueue.cpp windows/UpdateCore.cpp \
  -pthread -o /tmp/CoreTests && /tmp/CoreTests
```
</details>

---

## 致谢

本项目底层寄存器、设备控制工具及架构设计参考并致谢以下开源项目（均采用 MIT 协议）：
- [YiHoooong/Mimonitor_Toolbox](https://github.com/YiHoooong/Mimonitor_Toolbox)
- [HanHan666666/redmi-g-pro-27u-monitorswitch](https://github.com/HanHan666666/redmi-g-pro-27u-monitorswitch)
