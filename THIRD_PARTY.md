# 第一阶段内部构建的第三方来源

Windows capture、主机输入、Mac 窗口、Qt 启动器、Rust 授权状态和临时信令均为本仓库实现。端点及会话模块采用仓库 LICENSE 指定的 PolyForm Noncommercial 1.0.0。

- 对照使用 kiruna-labs/petal 提交 `7c3b34fd8ad76c838ffb1667893ed55b0387f1b3`。检查了 windows_screen_capture.rs 的 CreateForWindow 和 staging 读回、transport/publisher.rs 的 BGRA 转换、subscriber.rs 的轨道处理、compositor.rs、native_display.rs 及 windows_remote_control.rs。Petal 对照依赖 LiveKit SFU。工作机执行 `livekit-server --dev` 时缺少该程序，上游连接未复现。产品采用独立的 LAN PeerConnection，只复用相同发行标签的原生 WebRTC 库。[固定版本](https://github.com/kiruna-labs/petal/tree/7c3b34fd8ad76c838ffb1667893ed55b0387f1b3)
- 两端使用 LiveKit 发布的 Google WebRTC，标签 `webrtc-51ef663`。签出的 C++ 接口直接链接库，VP8 由 libvpx 软件编解码，BGRA/I420 通过随库 libyuv 转换，静止 BGRA 源像素经归档内的 [zlib](https://zlib.net/manual.html) 压缩和还原，声音使用同一归档的 Opus 和系统自带的 Windows WASAPI、Mac Audio Queue。WebRTC、libvpx、libyuv 和其他编入库的版权及许可文本随原始 ZIP 的 LICENSE.md 一起分发。下载哈希固定在 scripts/prepare-webrtc.py。[二进制发行](https://github.com/livekit/rust-sdks/releases/tag/webrtc-51ef663)
- Mac 控制台动态链接 Qt 6.11.1，使用 Qt Core、Gui、Qml、Quick、Quick Controls 和相应平台及布局插件。内部包携带 kit 的许可说明和版权文件。Qt 模块与自带依赖的 SBOM 位于 kit 的 sbom 目录。系统 AppKit/CALayer 代理仅依赖 macOS 系统库。正式分发前应按实际公开包再核对模块清单和相应义务。[Qt 源码档案](https://download.qt.io/archive/qt/6.11/6.11.1/)
- Rust 1.100.0 标准库沿用上游许可。设备签名、随机数、哈希与文件系统操作使用 ed25519-dalek、getrandom、sha2、zeroize 和 libc。自建服务使用 reqwest（rustls）、Tokio、ring、serde_json 与 base64。根目录 Cargo.lock 固定直接及传递依赖。[依赖清单](LICENSES/Cargo-dependencies.txt)列出全部目标的来源、版本、归档校验值及上游版权文件，随两端样包分发。Windows 使用系统提供的 Win32、WGC、D3D11、Shell、UI Automation 和 C++/WinRT SDK 接口。[Rust 许可](https://www.rust-lang.org/policies/licenses)
