# Redmi G Pro 27U Microphone · 原生 Windows 录音设备

此分支面向 Windows 11 x64。当前处于驱动构建和签名前验证阶段，不能作为已签名版本安装。已安装的 mic.3 伴侣可以继续使用，无需重装 APK。

## 已知证据

- 27U 真机曾在 mic.3 的独立传输测试中收到 981 帧，峰值 −25 dBFS。该次测试没有调用声卡，没有验证系统录音或音质。
- 原生路径保持 Android 端独立授权和加密传输。Windows 托盘通过 SetupAPI 仅查找 ROOT\GProMic 的捕获接口，读取其运行状态。用户已启用连接且 Windows 录音流进入 RUN 时才请求显示器音频。Windows 的设置页、音频服务和后台程序也可能持有录音流。停止共享仍以显示器开关为准。
- 传输格式为 48 kHz、单声道、16 位。驱动扩展到双声道 32 位整数，左右内容相同。20 毫秒预缓冲，上限 60 毫秒。欠载补零，溢出淘汰最旧样本。暂停或停止清空队列，重新启动时拒绝上一轮数据。应用停止到网络断开之间可能有在途帧。
- 无原生设备时保留现有 VB-CABLE 兼容模式。该模式会持续接收。无任何驱动时仍可做短时传输测试。不会自动安装第三方驱动或更改默认输入输出。

## 构建与签名

驱动基于 [Microsoft Windows-driver-samples 的 SimpleAudioSample](https://github.com/microsoft/Windows-driver-samples/tree/bc620750290b6bd463a8168ade5e54255ab9cac7/audio/simpleaudiosample)，固定源提交，构建时保留上游许可。prepare.py 移除播放设备注册和正弦波输入，接入项目内的音频队列。只构建一个采集端点。接口仅允许读取录音状态及提交或清空当前会话的音频，不提供音频读回命令。应用配对验证发生在托盘端，驱动的会话编号不是安全凭据。发布前需评估其他本地进程注入音频和多用户竞争风险。

在安装了 Windows SDK 26100、NuGet 和 Python 的 VS 2022 x64 开发者终端，使用空的 windows/build/native 目录运行以下命令。CI 见 .github/workflows/native-mic.yml。

```powershell
pwsh -File windows/native/build.ps1
```

输出中的 GProMic-review.cab 供发布者审核，内含驱动、安装信息、目录和调试符号。构建会解包对比哈希。Inf2Cat 成功不等于已签名。没有向微软上传任何内容。正式发布须由具备资格的发布者按[微软签名要求](https://learn.microsoft.com/windows-hardware/drivers/dashboard/code-signing-reqs)完成身份验证、相应测试和签名。不要关闭安全启动、驱动签名强制或内存完整性。

取得微软签名文件后，将 GProMic.inf、GProMic.sys、GProMic.cat 及上游 Microsoft-LICENSE.txt 放在同一目录。按现有 Windows 流程构建并放入原配套 APK 和 ADB 文件，再从开发者终端打包。

```powershell
pwsh -File windows/package.ps1 -SignedMicDriver C:\release\signed
```

打包脚本检查签名发布者和内核策略下目录对 SYS、INF 的覆盖，失败则中断。仅签名安装器包含原生驱动和设备安装助手，便携包不安装驱动。原生安装器需要管理员权限。安装器使用受保护的 Program Files 目录，普通版本使用当前用户目录。安装了旧版的用户应先退出旧托盘以免版本混用。

## 仍需验证

1. 在可还原的 Windows 11 x64 测试机验证加载、隐私权限、设备枚举、睡眠唤醒、断网重连、多进程录音、升级、回滚和卸载。先检查驱动验证器、HLK 音频测试和权限边界，再考虑日常电脑。
2. 未运行录音流时，确认无机身音频发送。打开录音应用并选择 Redmi G Pro 27U Microphone，检查电平、首字延迟、静音、失真和长时间漂移。关闭最后一个录音流后检查连接释放。
3. 分别在 DP、HDMI 下测试真实语音、回声及与系统语音助手的兼容性。检查停用后无残留声音。无权限或驱动缺失时确认没有回退到其他物理输入。
4. 卸载后确认只移除 ROOT\GProMic 和该驱动包，不影响已有声卡、系统音量、默认设备或 Android 配对。安装或卸载报错时应保留系统错误码。
