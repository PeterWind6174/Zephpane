# 第一阶段双机验证记录

2026-11-21，Mac 控制已登录的 Windows。两个独立构建目录生成相同产品编号 `phase1-53a12877b843`。两端本地测试、加密双机视频、测试窗口切换和启动包检查均通过。现场允许共享后的桌面、真实应用输入与 Dock 行为等待用户验收。[人工清单](README.md) · [构建与复测](../../BUILD.md)

## 机器、网络和产物

| 项目 | 本轮实测 |
| --- | --- |
| Mac | macOS 27.0.1（26A434），Apple M3 Max，36 GB。Qt 6.11.1 arm64、Xcode / SDK 27.2、CMake 4.5、Ninja 1.13.2、Rust 1.100.0。 |
| Windows | Windows 11 Pro Insider 10.0.26340 x64，i7-9700F、RTX 2070 SUPER。使用 Visual Studio Community 18 的 MSVC v143 14.44、SDK 10.0.26100.0、Rust 1.100.0。交互桌面仅枚举到 2560×1440 主显示器。 |
| 应用样本 | AppsFolder 探针枚举到 194 项。记事本 11.2609.11.0、计算器 11.2607.0.0、Edge 159.0.4402.13 均有可启动的目录记录和图标。应用冷启动及真实焦点另见 T04、T05。 |
| 连接 | Windows 向 Mac 发起初始信令。最终 WGC、视图切换和负载测试均选择局域网两端的 host/UDP 候选。Mac 向 Windows 发起的入站信令在当时的网络配置下超时。SSH 中继只承担开发部署和日志读取。 |
| Mac ZIP | `dist/phase1-53a12877b843/mac/Zephpane-mac-arm64.zip`；SHA-256 `203bf486ec47fb6435e0a8151cf7126afc9d6d97484edcfa511f121d0c948371`。新位置启动 Cocoa 应用，通过 ad-hoc 深度签名验证。 |
| Windows ZIP | `dist/phase1-53a12877b843/windows/Zephpane-phase1-53a12877b843-win-x64.zip`；SHA-256 `74a69f541eb94e1620980c7693885acecdde70d2832c0d9953a7607d15921dd7`。在 Windows 重新解压，主机可启动并输出相同编号，样本文档存在。 |

## 自动执行的验证

| 执行入口 | 结果与观察 |
| --- | --- |
| 两端 `cargo test --locked --offline` | 各 3/3 通过。验证旧代际、旧几何、错误目标、重放及撤权后的事件，同时保留相邻的有效源。信令拒绝通配及歧义地址。 |
| Mac `ctest --test-dir build/accept-mac --output-on-failure` | 3/3 通过。覆盖 WebRTC 视频和双向控制、QML 启动、窗口目录重放及独立签名代理。观察到不同应用有不同进程及 bundle ID，同应用可有多个窗口，单个代理退出后可以重建。 |
| Windows `scripts\build-win.cmd` 指向 `build/accept-win` | CTest 2/2 通过。覆盖 WebRTC 视频、控制及正常退出，原生应用黑名单匹配、撤销单一来源、关闭重开和旧输入拒绝。 |
| `peer_test --wgc` 双机模式 | 交互 Windows 桌面创建被蓝窗遮住的红色测试窗。Mac 从 VP8 解码得到遮挡位置的红色，发送变色请求后收到绿色及回执。全程采集专用窗口。 |
| `viewer_test liveWindowsCapture` | Windows WGC 进入真实 Mac Viewer 和签名原生代理。在整屏参数下呈现轨道 719，切换融合后在另一代理呈现 720，回收旧源，断开时清空。几何消息到图层提交各观测一次，分别 8.49、14.50 ms。此处整屏模式使用测试窗作为视频源。 |
| `viewer_test liveConsentDenial` 与 `deny-local.ps1` | Windows 已装包主机弹出现场授权框，测试只对自己启动的主机选择“否”。主机正常退出，Mac 已建立的 PeerConnection 断开，控制消息和视频帧均为零。 |
| 静态与发布验证 | `cargo fmt --all --check`、Clippy 的 `-D warnings`、`qmllint --max-warnings 0` 通过。新解压 Mac 包通过 `codesign --verify --deep --strict`，启动日志中的 29 条 Qt framework 加载来自包内，开发机 Qt 路径命中零。Windows 新解压包运行 `ZephpaneHost.exe --version` 成功。 |

单机 CTest 默认跳过需要另一个端点的 QtTest 用例。上表两项 live 测试分别指定地址，单独在双机执行。Mac 测试代理由系统记录了临时 bundle 的 sandbox extension 提示，代理启动、画面提交与清理断言均通过。Finder 层级按 T05 现场录像判断。

## 三档采集负载

用 `load_test` 在 Windows 交互桌面创建 192×128 的 WGC 测试窗，Mac 解码软件 VP8。每档约 8 秒，Mac 使用同一时钟采集 39 次控制回执 RTT。CPU 以一个逻辑核为 100%，RSS 单位为 KiB。

| 动态 + 静态窗 | Windows 采集帧 / Mac 解码帧 | 控制 RTT p50 / p95（ms） | Windows CPU / RSS | Mac CPU / RSS |
| --- | ---: | ---: | ---: | ---: |
| 1 + 0 | 111 / 111 | 11.8 / 18.2 | 7.03% / 55,892 | 5.32% / 18,656 |
| 3 + 0 | 347 / 345 | 12.7 / 18.1 | 10.93% / 61,924 | 6.48% / 21,392 |
| 3 + 6 | 407 / 465 | 12.7 / 36.7 | 14.25% / 72,908 | 9.72% / 27,776 |

三组分别收到 1、3、9 条轨道。静态画面可重复发送，采集计数与解码计数口径不同。释放后立即采样，Windows RSS 为 46,432 KiB，Mac 为 27,776 KiB。此次未采集逐进程 GPU。真实应用分辨率下的 Dock 点击到可交互帧、连续拖边与关闭后的资源趋势按 T13 补测。

## T01–T13 现场验收状态

“未执行”指整项现场判据尚未走完；已取得的局部证据可用于定位问题。“受阻”仅限所列缺少设备的步骤。

| 用例 | 现场状态 | 已有证据或需补的动作 |
| --- | --- | --- |
| T01 | 未执行 | 构建、两端新目录启动、拒绝授权已通过。现场核对双码、同意并看到完整桌面待测。 |
| T02 | 副屏受阻，主屏待测 | 交互桌面识别主屏。补主屏点击与第二块扩展屏的切换、命中。 |
| T03 | 跨屏受阻，真实应用待测 | 真机 WGC 遮挡变色已通过。补两屏应用自动聚合、边框与首帧。 |
| T04 | 未执行 | 三种样本均有目录项和图标。补计算器冷启动、已有 Edge 窗口唤回。 |
| T05 | 未执行 | 已验证签名进程身份和多窗口归组。补 Finder 遮挡下的逐图标激活与定向输入。 |
| T06 | 未执行 | 补本地移动、最小化及恢复前后的 Windows 矩形与内容对照。 |
| T07 | 未执行 | 补真实 Edge 标签拖出及两个新旧窗口的输入。 |
| T08 | 未执行 | 旧几何被拒的自动断言通过。补远端页面重新换行、拖边结束后的点击。 |
| T09 | 未执行 | 黑名单规则与失效绑定通过模块测试。补运行中修改并观察多窗、弹窗、整屏及解除规则。 |
| T10 | 未执行 | 补真实输入法选词、原生模态框、取消和确认关闭。 |
| T11 | 未执行 | 旧代际、重开的实例、撤权和重放已自动验证。补同名文档、现场抢焦点、按键释放及锁屏。 |
| T12 | 未执行 | 真实 Mac 代理退出重建、模式切换和断开清理已测。补 Windows 未保存内容与其余应用的现场对照。 |
| T13 | 未执行 | 三档测试窗口的资源与 RTT 已采样。补三种实际应用的激活、重排观感和性能记录。 |

## 故障与证据位置

- Windows 回环测试曾在退出时崩溃。定位到 WebRTC 系统音频设备析构后，为仅传输视频的第一阶段配置空音频设备。修复后 Windows 传输测试连续运行 15 次通过，最终构建 CTest 通过。
- Mac 代理曾因缺少图标而退出，已修复并复测。Qt 打包曾引入未用 SQL 组件的外部依赖并遇到嵌套签名错误，改用 import scanner 按实际 QML 依赖打包、逐层签名，新解压包已通过验证。
- 原版 Petal 的 SFU 对照受缺少 livekit-server 限制。其源代码与版本对照记录在[第三方说明](../../THIRD_PARTY.md)。
- 本机原始日志位于仓库的 `build/`，主要有 `final-mac-tests.log`、`final-win.log`、`final-wgc-mac.log`、`final-viewer-live.log`、`consent-denial.log`、`final-load-mac.log`、`relocated-dyld.log`。对应 Windows 日志位于 `%USERPROFILE%\ZephpanePhase1` 下的 `wgc-test.log`、`viewer-live.log`、`deny-test.log`、`load-test.log`、`displays.log`。现场录像及人工结论待测试者补录。
