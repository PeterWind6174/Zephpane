# 第一阶段内部构建的第三方来源

Windows capture、主机输入、Mac 窗口、Qt 启动器、Rust 授权状态和临时信令均为本仓库实现。端点及会话模块采用仓库 LICENSE 指定的 PolyForm Noncommercial 1.0.0。

- 对照使用 kiruna-labs/petal 提交 `7c3b34fd8ad76c838ffb1667893ed55b0387f1b3`。检查了 windows_screen_capture.rs 的 CreateForWindow 和 staging 读回、transport/publisher.rs 的 BGRA 转换、subscriber.rs 的轨道处理、compositor.rs、native_display.rs 及 windows_remote_control.rs。Petal 对照依赖 LiveKit SFU。工作机执行 `livekit-server --dev` 时缺少该程序，上游连接未复现。产品采用独立的 LAN PeerConnection，只复用相同发行标签的原生 WebRTC 库。[固定版本](https://github.com/kiruna-labs/petal/tree/7c3b34fd8ad76c838ffb1667893ed55b0387f1b3)
- 两端使用 LiveKit 发布的 Google WebRTC，标签 `webrtc-51ef663`。签出的 C++ 接口直接链接库，VP8 由 libvpx 软件编解码，BGRA/I420 通过随库 libyuv 转换，静止 BGRA 源像素经归档内的 [zlib](https://zlib.net/manual.html) 压缩和还原，声音使用同一归档的 Opus 和系统自带的 Windows WASAPI、Mac Audio Queue。WebRTC、libvpx、libyuv 和其他编入库的版权及许可文本随原始 ZIP 的 LICENSE.md 一起分发。下载哈希固定在 scripts/prepare-webrtc.py。[二进制发行](https://github.com/livekit/rust-sdks/releases/tag/webrtc-51ef663)
- Mac 和 Windows 统一工作区动态链接 Qt 6.11.1，使用 Qt Core、Gui、Qml、Quick、Quick Controls、SVG 和相应平台及布局插件。内部包携带 Qt 许可说明和版权文件。Windows 使用 [Qt 6.11.1 MSVC 2022 x64 官方组件](https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6111/qt6_6111_msvc2022_64/qt.qt6.6111.win64_msvc2022_64/)，附带 qtbase、qtdeclarative、qtsvg 的 CycloneDX 清单。Qt 模块和自带依赖的完整 SBOM 位于 kit 的 sbom 目录。系统 AppKit/CALayer 代理仅依赖 macOS 系统库。正式分发前应按实际公开包再核对模块清单和相应义务。[Qt 源码档案](https://download.qt.io/archive/qt/6.11/6.11.1/)
- Windows 内部试用包在应用目录内带有 Microsoft Visual C++ 运行库 14.44.35112 x64 的 msvcp140、msvcp140_1、msvcp140_2、vcruntime140 和 vcruntime140_1。来源为测试机 Visual Studio 安装目录的 VC/Redist/MSVC 下的 Microsoft.VC143.CRT。仅随应用加载，不运行系统安装器。这些文件保留 Microsoft 的版权及许可条款。
- Rust 1.100.0 标准库沿用上游许可。设备签名、随机数、哈希与文件系统操作使用 ed25519-dalek、getrandom、sha2、zeroize 和 libc。自建服务使用 reqwest（rustls）、Tokio、ring、serde_json 与 base64。根目录 Cargo.lock 固定直接及传递依赖。[依赖清单](LICENSES/Cargo-dependencies.txt)列出全部目标的来源、版本、归档校验值及上游版权文件，随两端样包分发。Windows 使用系统提供的 Win32、WGC、D3D11、Shell、UI Automation 和 C++/WinRT SDK 接口。[Rust 许可](https://www.rust-lang.org/policies/licenses)

### 视频路径及分发检查

- 静帧只复用上述 WebRTC 归档中带许可的 zlib。Windows 的 H.264 发送端使用操作系统 [Media Foundation 硬件编码器](https://learn.microsoft.com/en-us/windows/win32/api/mfapi/nf-mfapi-mftenumex)和[异步变换](https://learn.microsoft.com/en-us/windows/win32/medfound/asynchronous-mfts)，Mac 收端使用系统 [VideoToolbox](https://developer.apple.com/documentation/videotoolbox/kvtvideodecoderspecification_requirehardwareacceleratedvideodecoder)。Zephpane 实现协商、像素格式及码流适配。没有下载或附加显卡驱动或第三方 H.264 软件包。运行失败时重新发布 VP8 视频轨。Windows 与 Mac 各方向支持情况见试验记录。
- 这些平台接口和上游源码许可不能代替对具体地区、用途、第三方二进制和分发方式的审查。[Cisco OpenH264 说明](https://www.openh264.org/faq.html)针对其指定二进制，不能推定适用于这里的归档。未注册基于 OpenH264 或 FFmpeg 的 H.264 软件回退。对外分发前仍要对成品中实际链接的对象、[FFmpeg 条款](https://ffmpeg.org/legal.html)和编解码专利另行复查。本轮未对外发布。
- VP8 对照 [WebM 专利条款](https://www.webmproject.org/license/additional/)。AV1 需要另外核对 [AOM 专利许可](https://aomedia.org/license/patent-license/)及具体实现，HEVC 需单列设备支持与许可。两者均未在本候选版本协商或声明可用。
