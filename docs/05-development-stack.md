# 开发技术栈与环境基线

适用于[总体计划](04-master-plan.md)的首轮实现。表中的“采用”是工程决策，“已验证”仅指下文记录的实际构建或运行。开发机的系统和 SDK 版本用于复现，产品最低系统版本随安装包真机验收确定。

## 开发语言与框架

| 所属模块 | 采用的技术 | 实现边界 |
| --- | --- | --- |
| 端点共享界面 | **Qt 6.11.1、Qt Quick、QML、Qt Quick Controls、C++20**。布局与交互用 QML，C++ 负责模型、异步事件与渲染适配 | 三平台共用设备列表、模式设置、启动器和传输界面。传统桌面用一个查看窗口；融合时每个远端窗口对应一个无额外装饰的顶层承载面，原始菜单和保存框来自远端。 |
| 共享会话核心 | **Rust 1.100.0、Edition 2024、Cargo**。Qt 与 Rust 之间采用窄 C ABI，首轮把自有 Rust 核心构建为 staticlib；Qt 模块动态链接 | Rust 管身份、应用目录、授权、窗口绑定、通道和传输。跨边界用不透明句柄、显式长度和配对的释放接口；回调通过 Qt 事件队列回主线程。逐帧媒体走渲染适配层，避免把像素通过 QML 属性或 JSON 传递。 |
| 媒体与控制 | **原生 libwebrtc、Rust 绑定、ICE/STUN/TURN**。以参考资料固定的 Petal 版本所用的 libwebrtc/webrtc-sys 为首轮集成起点，使用原生 PeerConnection | 每对设备共享连接，按窗口绑定视频轨；控制、指针与大块数据分别调度。原型先协商双方可用的 VP8 软件路径，H.264 和硬件加速以实机协商及发行审查为准。引入时固定绑定版本、每平台原生库构建标识和校验值。[上游绑定与预编译库说明](https://github.com/kiruna-labs/petal/blob/7c3b34fd8ad76c838ffb1667893ed55b0387f1b3/THIRD_PARTY_NOTICES.md) |
| 服务端与自建 | **Rust、Tokio、Axum、Serde、SQLite、coturn**；首个自建包采用 Docker Compose | HTTPS/WSS 提供账号会话、设备登记与在线状态、连接授权、信令及短期 TURN 凭据。SQLite 存实例内用户、设备公钥与授权元数据，coturn 独立提供中继。信令和低频控制消息采用版本化 JSON，媒体和文件分块传二进制。Apache-2.0 服务端独立构建，公开协议及互操作样例与端点私有实现解耦。[Axum 文档](https://docs.rs/axum/latest/axum/) |
| 构建与测试 | **CMake 3.24+、Ninja、Cargo**。CMake 管 Qt、C++ 与系统桥接，Cargo 管 Rust 模块和服务端；端点构建由 CMake 调用匹配目标的 Cargo 产物 | 使用 CMake Presets 描述平台配置；首批可构建代码随附 Cargo.lock 和工具链文件。Rust 用 cargo test、rustfmt、Clippy，C++ 用 Qt Test/CTest，QML 用 Qt Quick Test、qmllint、qmlformat。跨设备验收单列。 |

Rust 版本取本次查到的官方 stable 工具链。第一次接入原生 WebRTC 时验证绑定、目标 ABI 和编译器组合，再将验证结果写入对应模块。[Rust 官方发行清单](https://static.rust-lang.org/dist/channel-rust-stable.toml) · [Rust 2024 Edition](https://doc.rust-lang.org/edition-guide/rust-2024/index.html)

### 官方与自建账号接入

复用成熟的 OpenID Connect（OIDC）身份提供方。桌面端用系统浏览器走授权码 + PKCE，服务端验证受信签发者、受众及令牌有效性，并在实例内把已验证的 `(iss, sub)` 映射为本地用户 ID。设备服务另行验证设备密钥和主机接入策略。官方运营自己的身份服务；自建包提供可在本地完成注册、登录及恢复的身份服务配置，也可接组织现有 OIDC。自建向导通过部署者控制的初始化入口创建首个账号，重复部署保留已有账号；结束时输出 HTTPS 服务地址。客户端可接受 IP 或域名，按地址验证证书；以 IP 登录时应使用包含该 IP 且受客户端信任的证书，局域网私有 CA 可由部署者配置。账号密码仅交给本实例的身份提供方，TURN 使用服务端另行签发的短期凭据。具体提供方、首台设备恢复和撤销传播时限在阶段二专项计划中选定并验证。[OIDC Core](https://openid.net/specs/openid-connect-core-1_0.html) · [原生应用授权流程](https://www.rfc-editor.org/rfc/rfc8252.html)

设备服务在认证后自动签发绑定设备公钥的短期授权，在线提前续期。OIDC 登录凭据、设备授权和 TURN 凭据各自独立。Rust 会话核心在每次握手验证双方的实例、账号、设备与授权时效，并验证本次连接中对方持有对应私钥。首轮离线建连目标是同局域网发现及本地信令交换；设备地址只用于定位，身份以验签结果为准。测试覆盖账号服务停机前后新建连接、双端不同到期时间、设备时钟异常、撤销到达和占用互斥。

## 平台实现与开发环境

| 平台 | 首选开发环境 | 系统适配 |
| --- | --- | --- |
| macOS | Apple Silicon，Qt macOS kit、Xcode/Apple Clang；Qt Creator 编辑 QML/C++，Xcode 调试 AppKit、签名和系统权限；Rust target 为 `aarch64-apple-darwin` | 用 **Objective-C++** 在 Qt/C++ 与 AppKit、CoreVideo、ScreenCaptureKit 之间桥接。控制端以 Metal 呈现；被控端用系统 API 发现和启动应用、获取获准画面。逐应用 Dock 由 macOS 适配层处理，优先验证可签名的应用代理与共享会话的窗口激活。 |
| Windows | Windows 11 x64，Visual Studio 2022 Build Tools、MSVC v143、Windows SDK、匹配的 Qt 6.11.1 MSVC x64 kit；Rust target 为 `x86_64-pc-windows-msvc` | Rust + windows-rs 调用 Win32、WGC 和 D3D11。整屏与逐窗分别授权；应用目录提供稳定标识和当前 Windows 应用原图标。Media Foundation 为后续硬编路径。控制端沿用 Qt Quick。 |
| Linux | 首个开发组合定为 Ubuntu 24.04 LTS x86_64、GCC 13、Qt 6.11.1 GCC kit；Rust target 为 `x86_64-unknown-linux-gnu` | Windows/macOS 双向路线完成后，先用共享 Qt 界面交付 Linux 控制 Windows 和 Mac。Linux 被控端后置，届时先测 GNOME Wayland，再测 KDE Plasma Wayland。通过 XDG Desktop Portal 申请 ScreenCast/RemoteDesktop，PipeWire 接帧；逐窗、多源、输入能力分别实测。Linux 控制端沿用 Qt Quick；X11 作为独立适配项。 |

Windows、Linux 是选定的开发目标，尚未在此轮构建。Qt 各平台 kit、编译器 ABI 和 Linux glibc 版本须匹配。[Qt 6.11 官方平台矩阵](https://doc.qt.io/qt-6.11/supported-platforms.html)

## macOS 开发机实测

2026-11-20 在 arm64 Mac 上核对。Qt 安装于用户目录，版本与模块均从 kit 本身读取。可用 `~/Qt/6.11.1/macos/bin/qt-cmake` 配置 CMake 工程；Qt Creator 中选择同一 Desktop kit。

| 项目 | 实际结果 |
| --- | --- |
| 系统和编译器 | macOS 27.0.1，Xcode 27.2（27B52），macOS SDK 27.2，Apple Clang 21.0.0 |
| Qt 和构建工具 | Qt 6.11.1，Qt Creator 20.0.0，CMake 4.5.0，Ninja 1.13.2。QtCore 含 arm64 和 x86_64 架构；本次生成 arm64 可执行文件 |
| 已发现模块 | Core、Gui、Qml、Quick、QuickControls2、Test、QuickTest；kit 附带 qt-cmake、qmllint、qmlformat、macdeployqt |
| Rust | 当前 shell 与常见安装位置未发现 rustc、cargo、rustup。Rust 核心、C ABI 及服务端编译仍待验证 |

在仓库外的临时 CMake 工程中，使用同一 QML 组件创建两个顶层 Window，各包含一个 Qt Quick Controls Button。实际运行的主要命令如下，均以该临时工程为工作目录。

```sh
~/Qt/6.11.1/macos/bin/qt-cmake -S . -B build -G Ninja -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build
QT_QPA_PLATFORM=offscreen QT_QUICK_CONTROLS_STYLE=Basic ./build/zephpane_qt_probe
./build/zephpane_qt_probe --present
```

配置、编译、链接通过。离屏运行创建两个 QML 顶层窗口；Cocoa 运行时两个窗口均收到 frameSwapped，渲染接口报告 Metal，程序自动退出。该验证使用普通 Qt 窗口与本地 QML 内容。远程视频、输入法、逐应用 Dock 身份、Qt 部署包和双端互控各有独立验收。

## 首轮集成的交付边界

- 本机先补齐 Rust 工具链，验证一个 Qt 操作能调用 Rust 并收到异步回执；全过程使用本机 Qt kit。平台绝对路径由开发者的 preset 或环境提供。
- Windows 主机和 Mac 控制端联测启动、呈现、关闭和模式切换。逐应用 Dock 以三个不同远端应用出现三个原图标为通过条件，点击其中一个图标只带起对应应用，同一应用拖出标签所建的新窗口归回原入口。
- Qt 首轮使用上述动态模块。首次打包核对模块许可证、可替换库、平台签名和第三方声明；需额外授权的模块单独决策。现有 Qt 安装仅用于确认开发能力，发行授权以实际选用条款和安装包为准。[Qt 6.11 许可](https://doc.qt.io/qt-6.11/licensing.html) · [仓库许可](../LICENSE)
