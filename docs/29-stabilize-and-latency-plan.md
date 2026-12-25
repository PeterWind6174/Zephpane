# 29 · 底盘收口、传输与编码低延迟优化及条件衔接 U1 界面迁移计划（S1～S5 + 可选 U1）

**2026-12-22 23:30 ～ 2026-12-23 09:00 · v1.8 · Mac → Windows 11 · 已由产品负责人确认 · 面向 Codex 通宵连续自主执行**

**2026-12-25 归档更新**　以下封包要求和校验记录仅对应当轮交付。旧底盘包 `phase1-f4da4653b514` 已清理，当前回退版本见[试用指南](25-release-tryout.md#回退)。

本计划承接 `phase1-41dbe3058ad6` 候选版、[公网试用反馈](28-public-session-feedback.md)，并结合对行业低延迟方案（macOS 传输策略与 Windows 被控端管线）的针对性吸收。

> 12 月 23 日追加决定。S5 按原规则暂停后，使用者明确接手现场验收并授权先本地提交、再单独启动 U1。下方时间门槛保留为原计划记录，最新交付见第五节末尾及[合并验收单](25-release-tryout.md)。

本轮采用 **「双检查点」通宵结构（明早 09:00 前交付）**：
- **第一阶段（必达 · S1～S5）**：升级线上自建服务 → 根治 4 个 P0/P1 → 合入轻量级传输与编码低延迟优化 → 全量单测与实机复验 → **先独立封出底盘终包 `dist/<S-build-id>/` 并完整保留**；
- **第二阶段（条件自动衔接 · U1）**：**仅当 S1～S5 全部通过、独立底盘包已封存、且当前时间早于 `06:00` 时**，自动无缝进入按 [Zephpane 交互原型](../prototype/Zephpane.html) 执行的 **U1 主窗口共用 QML 界面迁移**，于 **`08:15` 冻结功能并封出新版包 `dist/<U1-build-id>/`**（绝不覆盖 S1～S5 底盘包），**`09:00` 前**完成交付。若 S1～S5 超过 `06:00` 才完成，则直接收口交付底盘终包，不强开 U1。

---

## 一、保护边界、吸收/舍弃原则与工作纪律（开工前必读）

### 1. 只读保护区（严禁修改、删减或回退）
以下已真机验收的高权限与安全桌面代码继续锁定只读（打包原样编入）：
- `endpoints/windows/service/main.cpp`、`endpoints/windows/service/bridge-names.h`
- `endpoints/windows/host/system-bridge.h`、`endpoints/windows/host/system-bridge.cpp`
- `endpoints/windows/host/main.cpp` 中的 `serveSecureDesktop()`、`canElevateHuman()`、`bridgeElevatedInput()` 与 `WTS_SESSION_LOCK / UNLOCK` 放行逻辑
- `endpoints/windows/host/sharing.h` 中的 `elevatedInputHook()` 与 `lockBoundary` 逻辑

### 2. 技术取舍边界（明确做什么、不做什么）
- **保留 WGC 与 MFT 架构**：Zephpane 的核心特色是逐窗融合（依赖 WGC 单窗采集），MFT 硬件编码已验证支持 6 路并发与 Main10 HDR；**不重写为 DXGI DDA、不手写三家独立 SDK（NVENC/AMF/QSV）、不魔改 WebRTC 源码、不引入 KCP/QUIC、不引入任何需内核签名的驱动（虚拟声卡/HID 驱动/自研未签名 IDD）**。
- **精准吸收高性价比实战优化**：Windows 1 ms 系统定时精度（`timeBeginPeriod(1)`）与采集/编码线程优先级、MFT VBV 缓冲/速度预设/长 GOP 按需关键帧、公网 dcSCTP 低 RTO 与控制通道隔离、WebRTC 原生桌面 Field Trials、隐私屏防窥完善（光标与置顶守卫）及虚拟屏 CCD `1610` 忙碌重试。
- **不改既有产品底线**：主动断开/退出隐私屏**不锁屏**；不做跨平台扩展、公证签名、WOL、物理断网实测；保留历史回退包 `dist/phase1-7fb30e09244c` 与 `dist/phase1-5b274cf47025`；**本轮不私自 `git commit` / `git push`**。

### 3. 执行与验证纪律（80% 开发 / 20% 实机验收 · 08:15 封包 · 09:00 交付）
1. **先编码一次到位，再集中短测**：每个里程碑一次写完代码 → 一次编过 → 1 次短平快验证找齐问题 → 集中修净；严禁新写彩色闪屏探针、超百行测试脚本或长时挂机压测。
2. **全程自主推进不卡停**：具备 `ssh win`、自建服务器升级与 Computer Use 全套开发测试权限，常规操作不要停下来请示；单点受阻超 30 分钟先用稳妥兜底落地并记录限制，立即推进下一项。
3. **Computer Use 仅限真人视角集中走查**：在 S4（以及若触发 U1 时的 U1 收尾）各做 1 次真人路径走查；若单次 Computer Use 工具异常无响应，避免死等，记录边界继续收口。
4. **汇报极简**：每完成一个里程碑汇报 **≤ 12 行**，同步记入本文「五、执行进度」。

---

## 二、第一阶段（必达 · S1～S5）：底盘彻底收口与低延迟优化

### S1 · 升级线上自建服务并核实 `personal_devices` 全链路
- **根因**：仓库最新服务端 [server/src/service.rs](../server/src/service.rs) 已声明 `"personal_devices": true, "persistent_device": true`，但线上自建服务器仍在运行旧版二进制，导致外网 Mac 登录后 `personalDevices == false`，连锁引发公网高清融合静默降级、隐私屏按钮隐藏。
- **实施要求**：
  1. 先对线上自建服务器的旧二进制、数据库与配置做带时间戳的完整备份（严禁破坏 HTTPS 证书、实例公钥、已有用户与设备信任、TURN 端口 `48743 / 48748 / 49180–49199` 及管理入口公网 404 策略）。
  2. 使用与当前仓库一致的最新服务端构建包升级线上 `zephpane-server` 并平滑重启。
  3. 验证 `/v1/info` 已返回 `"personal_devices": true`、实例公钥不变、登录/设备列表与 TURN 正常；留存一键回退命令。

---

### S2 · 根治 4 个 P0/P1 已知问题
1. **P0 · 公网连接高清融合（含明确降级提示）**
   - **源码位置**：[endpoints/macos/viewer/Pairing.cpp](../endpoints/macos/viewer/Pairing.cpp)、[endpoints/ui/FusionChoice.qml](../endpoints/ui/FusionChoice.qml)、[endpoints/macos/viewer/Fusion.cpp](../endpoints/macos/viewer/Fusion.cpp)。
   - **修复要求**：核对升级后同账号公网（P2P/中继）与局域网直连的 `personalDevices` / `owner` / `zeph::Layout` 协商链路，确保同账号公网选择「高清融合」正常迁入虚拟屏；任何原因回退标准融合时**禁止静默降级**，必须明确说明原因与当前实际模式。
2. **P0 · 隐私屏入口常驻可见 + 防窥体验补强**
   - **源码位置**：[endpoints/macos/viewer/StatusPanel.h](../endpoints/macos/viewer/StatusPanel.h)、[endpoints/macos/viewer/Fusion.cpp](../endpoints/macos/viewer/Fusion.cpp)、[endpoints/macos/viewer/Agent.mm](../endpoints/macos/viewer/Agent.mm)、[endpoints/macos/viewer/DesktopShell.mm](../endpoints/macos/viewer/DesktopShell.mm)、[endpoints/windows/host/privacy-screen.cpp](../endpoints/windows/host/privacy-screen.cpp)。
   - **修复要求**：
     - **Mac 端常驻入口**：取消 `if (v.privacyAvailable())` 整块隐藏按钮的做法。已连接会话中，Mac 菜单栏面板与整屏工具栏均**常驻显示「Windows 隐私屏」开关**；不满足条件时置灰禁用并用 tooltip/副文案说明具体原因（如仅观看、临时协助、旧服务不支持、安全桌面期间等）。
     - **Windows 端补强**（沿用现有独立线程 + `WDA_EXCLUDEFROMCAPTURE` + `Ctrl+Alt+P`，**不锁屏**）：
       - 定时或在收到窗口层级变动时轻量化重申 `HWND_TOPMOST`，防止其他置顶窗盖过黑屏遮罩；
       - 可选模块：动态加载 `Magnification.dll` 调用 `MagInitialize` / `MagShowSystemCursor(FALSE)` 隐藏物理黑屏上的本机白色鼠标指针（退出/析构必须逆序 `MagShowSystemCursor(TRUE)` → `MagUninitialize`；先在实机核实隐藏物理光标不影响 Mac 端远端光标形状同步，若会影响或加载失败则自动跳过该可选模块，绝不阻塞隐私屏开启，也绝不残留不可见光标）。
3. **P0 · Mac 断开连接后彻底杜绝偶发退出账号**
   - **源码位置**：[endpoints/macos/viewer/Viewer.cpp](../endpoints/macos/viewer/Viewer.cpp)（`endSession()`、`closeSession()`、`disconnectHost()`）及 `session-core/src/service.rs`。
   - **修复要求**：
     - 彻底解耦「断开远控会话」与「退出账号登录」：除用户主动点击「退出账号」或服务端明确返回凭据/设备撤销外，严禁因 `!connected()` 或 `service->returnToLobby()` 短暂失败/抛异常就在 `closeSession()` 中执行 `service.reset()`；
     - 返回大厅失败时保留 `service` 与已保存登录状态，进入可控重连/离线恢复态并自动重试；保留主动退出账号立即清除登录态的行为；补齐自动化单测覆盖断流瞬间点断开、`returnToLobby` 失败与主动退出三个分支。
4. **P1 · 彻底消除融合模式弹出菜单黑框**
   - **源码位置**：[session-core/native/window-corners.h](../session-core/native/window-corners.h)、[endpoints/windows/host/main.cpp](../endpoints/windows/host/main.cpp)、[endpoints/macos/viewer/Agent.mm](../endpoints/macos/viewer/Agent.mm)。
   - **根因**：见 [记事本菜单截图](assets/28/notepad-menu.png)，Win11 XAML 菜单左/右/下三边自带 ~12–16 px 透明投影留白，视频编码丢弃 Alpha 后变为粗黑框；现有 `WindowCorners::measure()` 第 36 行 `if (alpha(0, 0) || !alpha(0, size)) continue;` 遇到整边透明留白直接跳过。
   - **修复要求**：
     - 扩展 `WindowCorners`（保持对旧端协议兼容）：对存在透明外框留白的窗口/菜单，先严格基于 BGRA Alpha 平面测出真实不透明主体矩形的**四边缩进（`left / top / right / bottom` inset）**，再在该主体矩形内测量四角圆角；
     - 在 Mac 端 `Agent.mm` 的 `CAShapeLayer` 遮罩中同时应用外框缩进与内侧圆角，将透明投影黑边干净裁除（绝不误裁无 Alpha 窗口的黑色像素），保持画面区域与鼠标点击坐标 100% 对齐；
     - 补齐单元测试（普通圆角窗 / 三边带透明阴影留白的 XAML 菜单 / 全不透明直角窗 / 无 Alpha 平面窗），真机核对记事本「文件」菜单、右键菜单与二级子菜单边缘自然无黑框。

---

### S3 · 轻量级低延迟与抗卡顿优化（Windows 编码/调度 + WebRTC 传输 + CCD 韧性）
每一项均为低改动、高收益、零驱动/零 WebRTC 魔改的实战优化：

1. **Windows 1 ms 定时精度与媒体线程调度（消除 15.6 ms 隐性休眠卡顿）**
   - **现状发现**：Windows Host 全仓未调用 `timeBeginPeriod(1)`，而 [mf-encoder.cpp](../endpoints/windows/host/mf-encoder.cpp) `wait()`（`sleep_for(1ms)`）、[main.cpp](../endpoints/windows/host/main.cpp) 采集主循环（`sleep_for(2ms / 4ms)`）与 [win-sound.cpp](../endpoints/windows/host/win-sound.cpp)（`sleep_for(4ms)`）在默认 15.6 ms 系统时钟粒度下，一次 1 ms 休眠即可造成整帧（15.6 ms）额外延迟与 60/120 Hz 抖动。
   - **优化**：在活跃远程会话期间用 RAII 封装 `timeBeginPeriod(1)` / `timeEndPeriod(1)`（会话结束或进程退出自动释放，闲置待命不耗电），并对采集/编码/音频工作线程启用 MMCSS（`AvSetMmThreadCharacteristicsW(L"Games" / L"Pro Audio")`）或适当优先级提升（失败自动降级不影响运行）。
2. **MFT 硬件编码器超低延迟参数补齐 + 长 GOP 按需关键帧**
   - **源码位置**：[endpoints/windows/host/mf-encoder.cpp](../endpoints/windows/host/mf-encoder.cpp)、[session-core/native/video-policy.h](../session-core/native/video-policy.h)。
   - **优化**：
     - 在 `HardwareEncoder::start()` 中安全补充可选低延迟属性（均通过现有 `set()` 尝试，驱动不支持则静默忽略不影响初始化）：
       - 紧凑 VBV 缓冲：`CODECAPI_AVEncCommonBufferSize` 设为约 **5 帧码量**（`rate * 5 / fps` 合理限幅），抑制 MFT 默认 1 秒大 VBV 带来的码率突发与排队延迟；
       - 速度优先：`CODECAPI_AVEncCommonQualityVsSpeed`（低值偏速度）、关闭不必要的前瞻/重排；
     - 将 `avcGopFrames()` 在 `forceSupported == true` 且硬编正常响应 PLI 的路径上拉长周期 GOP（如 `hz * 60` 或驱动允许上限），靠按需 PLI 恢复并维持 ≥ 500 ms 最小关键帧冷却，消除原先每 8 秒强插大 IDR 造成的周期性卡顿尖刺。
3. **公网/中继 dcSCTP 低 RTO + 控制/大包通道隔离（根治「偶发控制超时」）**
   - **源码位置**：[session-core/native/interactive-sctp.h](../session-core/native/interactive-sctp.h)、[session-core/native/peer.cpp](../session-core/native/peer.cpp)。
   - **优化**：
     - 将低延迟 dcSCTP 定时（`delayed_ack_max_timeout = 20 ms`、`immediate_sack_under_cwnd_mtus = 16`、公网合理下限 `rto_min = 100 ms`、`rto_initial = 320 ms`，保持拥塞控制与可靠有序保证）扩展到外部/公网连接；
     - 审查 `zephpane/1` 控制通道上的消息载荷，确保大体积非实时载荷（应用目录/图标、大批量状态快照等）不阻塞高频键鼠输入与心跳回执（通过低优先级通道分离或分片限流避免队头阻塞）。
4. **WebRTC 原生桌面低延迟 Field Trials + 公网起步码率调优**
   - **源码位置**：[session-core/native/peer.cpp](../session-core/native/peer.cpp)。
   - **优化**：核查当前 pinned WebRTC 原生支持的桌面交互 Field Trials（如 `WebRTC-Pacer-FastRetransmissions/Enabled/`、`WebRTC-FlexFEC-03-Advertised/Enabled/`、`WebRTC-FlexFEC-03/Enabled/` 等），通过 `PeerConnectionFactoryDependencies` 局部注入（不污染全局），双端单测验证稳定无崩溃；将公网 `start_bitrate_bps` 从 `2 Mbps` 适度上调至 `4～5 Mbps` 缩短开屏模糊爬坡期。
5. **虚拟屏 CCD 还原韧性小增强**
   - **源码位置**：[endpoints/windows/host/virtual-display.cpp](../endpoints/windows/host/virtual-display.cpp)。
   - **优化**：当 `SetDisplayConfig` 还原拓扑偶发返回 `1610`（`ERROR_INVALID_DISPLAY_ADAPTER` / 驱动切换瞬时忙碌）时，等待 ~1200 ms 后安全重试一次再判定失败，提升切屏/断开还原成功率。

---

### S4 · 底盘封包（独立保留）与一次性全量实机复验
1. **单测全绿 + 保护区核对**：Mac `ctest -L offline` 与 Windows 核心 CTest 全绿；核对只读保护区与基线 100% 一致。
2. **产出独立底盘终包至 `dist/<S-build-id>/`**（Mac `.app`/`.dmg`/`.zip` + Windows `ZephpaneSetup-*.exe`/便携 ZIP + Server 包 + `SHA256SUMS`），升级 Windows 开发机并验证服务/工作台/双网络防火墙规则。**即使后续触发 U1，也必须永久保留本底盘终包不覆盖**。
3. **用 Computer Use 按真实用户顺序做 1 次集中走查（清账图一 + 图二全部可测项）**：
   - ① **公网同账号全闭环**：核验 `personal_devices` 生效 → 进入**高清融合**（拖宽资源管理器 → 断开 → 重连直进高清 → 切回标准后**核对资源管理器尺寸 100% 还原**）→ 核对记事本「文件」菜单、右键菜单与二级子菜单**无黑框** → 多次断开确认 **Mac 不掉登录**；
   - ② **隐私屏闭环**：菜单栏面板与整屏工具栏均可直接看到开关 → 开启后 Mac 画面正常、Windows 物理屏黑屏遮挡（若启用光标隐藏确认 Mac 端光标正常）→ 验证 `Ctrl+Alt+P`、安全桌面、断开三种退出路径均 100% 撤除无残留；
   - ③ **流畅度与视频播放**：在融合与整屏播放真实动态视频/连续滚动，观察帧率、延迟与键鼠跟手度，确认无周期性卡顿与控制超时；
   - ④ **托盘映射与跨应用拖放**：检查 Mac 菜单栏面板中的 Windows 托盘图标与点击唤起；实测 Finder 拖文件到资源管理器、记事本等不同融合窗口；
   - ⑤ **Windows 图形安装向导走查**：验证安装/升级/旧缓存清理/卸载图形界面无阻断；
   - ⑥ **三类网络路径分测**：同账号局域网直连、同账号公网（记录实际 P2P/中继）、无账号隔离配置局域网 6 位码配对（测完恢复用户日常登录态与设备信任）；
   - ⑦ **明确标明客观硬件未测边界**：120 Hz 显示实感（若当前显示器/虚拟屏最高 60 Hz 则明确注明）、WOL、物理拔网线断网。

---

### S5 · 底盘阶段文档收口
- 立即将 S1～S4 结果更新至本文「五、执行进度」、[28 · 公网试用反馈与晚间待办](28-public-session-feedback.md)（勾选已解决项）和 [25 · Zephpane 试用与回退](25-release-tryout.md)。
- **检查时间闸口**：
  - 若此时 **已过 `06:00`** 或 S1～S4 有阻塞未清，直接更新 `README.md` 与 `docs/README.md` 并收口交付 `dist/<S-build-id>/`；
  - 若此时 **早于 `06:00` 且 S1～S4 全部顺利通过**，自动进入第三节 **条件阶段 U1（主窗口共用 QML 界面迁移）**！

---

## 三、第二阶段（条件自动衔接 · U1 · 仅早于 06:00 启动，08:15 封包）

严格以用户定稿的 [prototype/Zephpane.html](../prototype/Zephpane.html)（SHA-256 `dfd3e767...`）为视觉与交互基准，遵循用户已拍板的 **3 条铁律产品口径**：
1. **远程协助确认机制**：输入「设备 ID + 临时验证码」发起连接后，**保留 Windows 端弹窗由本机用户点击一次「接受 / 拒绝」**（协助结束不保留长期信任）。
2. **暂无后端的远期占位入口**：官方服务登录、在线检查更新、Mac 被控 / Windows 主控入口、单应用 4 路混音、设备分组等未接后端的功能，**保留原型入口，点击后统一弹窗提示「正在开发中」**（与原型 `unavailable()` 风格一致）。
3. **融合与整屏顶栏边界**：
   - **融合模式**：**保持 macOS 桌面绝对纯净**，不在桌面顶部叠加悬浮状态条或控制条，所有控制收敛在 Mac 顶部菜单栏快捷面板中；
   - **整屏模式**：保留并打磨顶部可折叠控制条与状态条。

### U1 实施范围（仅改 `endpoints/ui/*.qml` 共用主窗口，不破坏底层业务逻辑与只读保护区）
1. **统一设计令牌（[Design.qml](../endpoints/ui/Design.qml) + 基础控件）**：按 `prototype/Zephpane.html` 更新浅色/深色/高对比色板、圆角（`17px` 卡片 / `9px` 控件）、字号层级、阴影/描边与等宽分段选择器样式。
2. **统一跨平台主壳与左侧导航（[Main.qml](../endpoints/ui/Main.qml) / [HostWindow.qml](../endpoints/ui/HostWindow.qml) / [WorkspaceSidebar.qml](../endpoints/ui/WorkspaceSidebar.qml)）**：
   - 左侧导航对齐原型：主区「设备 / 远程协助 / 应用 / 文件 / AI Agent」，底区「连接体检 / 设置 / 个人账号头像卡」，连接中显示侧栏实时会话卡；
   - 顶部栏对齐原型：页标题 + 快速搜索（`⌘K` / `Ctrl+K`）+ 右侧主按钮（如「添加设备」「重新体检」）。
3. **核心四页重点重塑**：
   - **设备页（[Dashboard.qml](../endpoints/ui/Dashboard.qml) / `HostWindow.qml`）**：每台设备增加常驻「连接设置」展开按钮与箭头（保留点名称展开），展开区清晰展示「自动 / 局域网 / 自建服务」与「标准融合 / 整屏 / 高清融合」卡片说明并按设备自动保存；公钥与权限明细收进「权限与详情」抽屉/弹窗；
   - **独立「远程协助」页**：接入现有邀请码/协助能力（遵循「保留 Windows 接受/拒绝弹窗」口径），上半区本机允许协助开关 + 设备标识与临时码，下半区输入对方信息发起协助；
   - **独立「连接体检」页**：承接现有 `Checkup.qml` / `ConnectionCheck`，采用左右双栏「本机环境检查 + 远程连接体检」清晰布局；
   - **设置页（[Preferences.qml](../endpoints/ui/Preferences.qml)）**：8 个标签等宽对齐（`常用 / 账号 / 接入设置 / 权限管理 / 显示 / 键鼠与快捷键 / 外观 / 高级`），窄窗口清晰可读；将账号登录/配置/退出统一迁入「账号」页，设备页账号状态一键跳转至此页；未接后端的占位入口点击提示「正在开发中」。
4. **U1 封包与收尾（`08:15` 准时冻结，`09:00` 前交付）**：
   - 跑通 Mac `ctest -L offline` 与 Windows 工作台 UI 单测（更新受新界面影响的 QML `objectName`/导航断言，不降低覆盖率）；
   - 封出独立 UI 新版包 `dist/<U1-build-id>/`（完整保留 `dist/<S-build-id>/` 底盘终包与历史回退包）；
   - 用 Computer Use 做 1 次快速界面巡检（确认 Mac 与 Windows 主窗口无重叠/截断、深浅色正常、设置 8 标签等宽、设备展开连接设置正常、能从新界面成功连接 Windows）；
   - 更新 `README.md`、`docs/README.md`、`docs/25-release-tryout.md`、`docs/28-public-session-feedback.md` 与本文「五、执行进度」。**原生壳层（U2：菜单栏面板/共享悬浮窗深度换皮）与外围壳层（U3：安装向导/Web 后台）留待下一轮，不在 `08:15` 后强塞。**

---

## 四、交付检查清单（明早 09:00 前必须清晰给出）

- [x] 只读保护区与 `f601bb7` 一致，Mac 与 Windows 的相关源码摘要相同。定稿 HTML 未改。
- [x] 自建服务已升级并复核。升级前后能力与回退命令见第五节 S1。
- [ ] 四项反馈中，高清融合与还原、登录保持、菜单黑框已通过本轮实测。隐私屏开启及退出仍待现场核对。
- [x] 低延迟前后对照见第五节 S3。两组各 70 次控制均无超时，真实视频播放观感留给现场。
- [x] 各项实机结果与未覆盖范围见下表。
- [x] 当时独立封存底盘终包 `phase1-f4da4653b514`，清单 7/7 校验通过，清单 SHA-256 为 `076eeb1963b4d2b6fab44deb582ffbd26f3c886e12bf1880a6da3c7328648b3d`。旧包与回退包保留。
- [x] U1 开始前按追加指示在本地提交底盘 `391e47b`，未推送。U1 源码与文档保留在工作区。
- [x] [U1 独立包 610ebc03ab25](../dist/phase1-610ebc03ab25/) 与[校验清单](../dist/phase1-610ebc03ab25/SHA256SUMS)已交付。
- [ ] U1 的现场连接与底盘待验项见[合并验收单](25-release-tryout.md)。

### 实机验收

本次集中走查从 [14842c4e49b3](../dist/phase1-14842c4e49b3/) 开始。发现 DPI 还原问题后升级 Windows 至 [91bff8161837](../dist/phase1-91bff8161837/) 复查，Mac 保持原登录实例。终包 `f4da4653b514` 补充隐私屏修正并通过双端非交互测试，未再做第二轮桌面走查。

| 项目 | 本轮结果与边界 |
| --- | --- |
| 应用与服务端 | 自建 HTTPS 和 TURN 继续使用原端口，公网管理路径返回 404。Linux 发行包内服务程序摘要与线上相同。Windows 安装向导升级成功，服务、工作台与两类网络规则已查，卸载页点了取消。安装清单另用隔离测试，日用机器只预览缓存清理，未执行卸载。 |
| 同账号局域网 | Mac → Windows 11，实际直连，约 8 ms。旧配对继续使用原身份。 |
| 同账号公网 | 两机仍在同一 Wi-Fi。用仅限 Zephpane 的临时防火墙规则排除同网直连，实选公网 TURN UDP。规则已移除。旧的自建授权需 Windows 一次确认，本次只加窗口布局。多次断开仍在线，设备列表恢复。 |
| 无账号局域网 | 隔离配置监听 48730，起始信任数为 0。自动审批拒绝在临时工作台点击「添加 Mac」，要求明确授权临时设备和权限范围。未输入六位码，连接请求未获接受，未建立信任。已移除临时配置，恢复日常服务。 |
| 高清融合 | Zako 5 虚拟副屏 3024×1890，试用时缩放从 150% 到 200%。修正版 Windows `91bff8161837` 与 Mac 同协议 `14842c4e49b3` 经 TURN UDP 47 ms，拖宽到 1234×830，重连 51 ms 直进高清。一次切回标准后 4 秒观察，资源管理器和记事本分别恢复原先 1035×833、1910×1018。主屏 100%，副屏回 150%，无残留还原记录。升级后最初两次连接未成功，自动返回列表，未要求重输密码。 |
| 隐私屏 | Mac 菜单栏面板可见开关，Windows 本机操作时会置灰。局域网和中继下点开后均未确认开启，状态仍为关闭。终包调整了 Windows 遮罩初始化顺序，增加失败原因常驻提示。整屏工具栏和改动后的实体屏遮挡、Mac 画面、快捷键、安全桌面与断开退出均待实测。 |
| 菜单与键鼠 | 记事本「文件」、二级菜单、正文右键未见黑框，菜单项可点。未量测每个像素或每个应用。 |
| 视频 | Windows Edge 与播放器均播放了动态视频，Mac 创建对应融合窗口。受应用访问权限限制，未能在 Mac 上直接判断融合和整屏播放的流畅度。下面 S3 的离屏数据只衡量传输和解码。 |
| Windows 托盘 | Windows 折叠区关闭时仅见 8 个隐藏窗口。展开后 Mac 约 8 秒内显示 10 个有名称的托盘图标，点 NVIDIA 打开 1298×942 的应用。Everything 未见窗口，未验证所有第三方应用。 |
| Finder 拖放 | 已在 Finder 定位两份测试文件。工具无法可靠地跨应用拖入融合窗口，未投放。`viewer_transfer_isolated` 验证了模拟拖放和文件读写，真实拖放到资源管理器、记事本仍待验。 |
| 未测环境 | 120 Hz 显示实感、WOL、手机热点、拔网线。电脑前无人，实体屏遮挡仍需现场确认。 |

---

## 五、执行进度

### S1 · 12 月 22 日 23:46 完成
- 先备份旧程序、SQLite、实例密钥、HTTPS、代理、TURN 及服务配置。隔离解包校验成功，数据库完整性和账号、设备信任核对通过。
- 用 `sh server/deploy/build-linux-macos.sh` 构建，线上仅重启控制服务。程序 SHA-256 前缀由 `d7f357efba73` 变为 `3f2da13a4fdc`。公网 `/v1/info` 从缺少两项声明变为 `personal_devices=true`、`persistent_device=true`。证书、实例公钥、原端口和管理入口 404 均保留。
- `check_public_service.py` 和双端 `service_test --public-route` 通过。隔离账号从 Mac 控制 Windows，双方实选 TURN UDP，3.12 秒收到首帧回执（含测试轮询），取得布局权限，控制回执及原身份回大厅正常。已撤销测试设备、禁用测试账号。实际窗口迁移留 S4。
- 无活动会话时执行 `ssh relay /var/backups/zephpane-internal/S1-20261222T2341/rollback` 可回退旧程序，沿用兼容的在线数据库。

### S2 · 12 月 23 日 00:03　四项修复已编译，真人验收留在 S4

- 发现旧公网设备只有普通授权，不能靠更新服务自动扩大权限。选择高清时由 Windows 一次确认，核对同账号、原绑定和现有授权后只增加布局能力，保留原有效期及其余限制。服务、授权、虚拟屏或迁移失败均提示实际模式及原因。
- 菜单栏面板、整屏工具栏保留隐私屏入口与不可用原因。遮罩定期检查层级，仍由本机快捷键、安全桌面和会话租约撤销。远程指针依赖 Windows 的可见标志，先跳过可选的全局藏指针。
- 断开只释放媒体和本次权限，回大厅失败保留原客户端，隔离旧票据后退避重试。Mac 独立账号 `check_saved_login.py` 通过，含未建流取消、服务离线恢复和主动退出。
- 菜单遮罩只依据 BGRA 透明度，测四边投影再处理内侧圆角，原始鼠标视口不变。双端 `transparent_window_corners` 与 Windows 工作台模型、QML 共 3 项通过。
- `cmake --build` 双端成功。Mac 首轮 31 项通过，1 项旧文案断言仍期待「已断开」。按定稿更新为「已断开连接」后定向 7 项全过，完整回归在 S4。

### S3 · 12 月 23 日 00:17　低延迟与恢复

- 双端 `cmake --build` 产出 `phase1-14842c4e49b3`。媒体活动时申请 1 ms 计时，采集和音频用 MMCSS，编码只临时提级。MFT 实收 H.264 60 Hz、3600 帧 GOP、160750 bit VBV 与速度优先，强制关键帧冷却 500 ms，驱动拒绝或忽略时回短 GOP。
- 公网起始 4.5 Mbps。锁定的 Windows 库缺少 `FieldTrials::Create` 符号，改由每个 WebRTC 工厂持有 `FieldTrialsView`，只启用已注册的快速重传与关键帧清队，未另开 FEC 流。图标协商独立低优先级流，旧端限流，权限与移除仍走可靠控制流。
- 实际还原用 `ChangeDisplaySettingsExW` 和 CCD 查询、DPI 调整。只对 CCD 直接返回的 1610（ERROR_BAD_CONFIGURATION）等待 1200 ms 再解析一次设备，身份与快照检查不变。双端 5 个定向 CTest、Mac 图标先到/后到通过，顺手纠正旧限帧测试 3 处失败返回真。
- 同一 Wi-Fi、host/udp、双机离屏 H.264 1080p60 各 30 秒，`check_comparison.py` 两组通过。解码 1799→1800/1800，最长帧距 57.9→37.9 ms，控制到解码中位/P95 为 24.0/33.6→20.8/29.7 ms。控制均 70/70，P95 10.7→10.3 ms，P99 11.7→19.9 ms，像素平均绝对误差 1.51→1.79，单次样本不保证尾延迟或画质改善。
- 真 dcSCTP 虚拟时钟模拟 64 ms RTT 丢首包，最长消息间隔 733→400 ms。公网隔离账号两端仍实选 TURN UDP，首个媒体回执 3.27 秒（优化前 3.12 秒，含轮询），控制、布局授权、原身份回大厅均通过。

### S4 · 12 月 23 日 01:10　终包已封存，实机部分通过

- 基于 `f601bb7` 对照 Mac 和 Windows 源码，5 个整文件、3 段函数与 WTS 分支均一致，原型摘要保持不变。Mac 非交互 CTest 40/40（含 offline 3），Windows 42/42。Cargo 工作区 53 项、独立服务端 13 项通过。默认忽略的 1 GiB 续传未跑。
- 首包 `phase1-14842c4e49b3` 保留不动。Windows 通过图形向导从 `41dbe3058ad6` 升级，卸载停在确认页，缓存仅预览。安装版服务和工作台正常，TCP/UDP 本地子网规则在 Private / Public 均启用。未在日用配置上执行卸载或清缓存。
- 同一自建账号，Mac → Windows 11，实选局域网直连约 8 ms。只临时排除该应用到本机的同网路径，实选公网 TURN UDP（109 ms、重连 50 ms），随后确认测试规则已清除。旧长期配对一次确认只补窗口布局，原文件权限不变。拖宽资源管理器后断开，再连直接进入高清，多次断开账号仍在线。
- 首包在 Zako 虚拟副屏从 200% 回 150% 时，原屏上的资源管理器从 1035×833 变成 511×413。首次未落稳的记录没进入后续复查，手动再切才还原。改为在回到目标屏后按物理坐标校正，在 200、500 ms 仅重试未完成的窗口，保留手动移动时的保护。
- 修正版 `91bff8161837` 复验成功，资源管理器与记事本各恢复原尺寸，记事本菜单未见黑框。隐私屏入口可见，未确认开启。终包在完全透明时检查遮罩采集排除状态，失败提示保留在 Mac 开关旁，实体效果未复验。
- 双端最后一轮 `ctest` 全过。用 `package-mac.sh`、`package-win.ps1 -WithService` 和 `server/deploy/package.py` 生成 `phase1-f4da4653b514`。`check_packages.py --inspect-release`、DMG 挂载、`codesign --verify --deep --strict` 与 7 项 SHA-256 均通过。
- 确认无活动会话后用同版安装载荷升级 Windows，复查 `Running / Auto / Ready`，主机及服务摘要匹配，未残留临时防火墙规则、音频进程、显示还原记录或本程序的 NVENC 会话。Mac 保留已登录的首包实例。
- 无账号隔离配对在「添加 Mac」处被自动审批拒绝，未建信任。隐私屏、视频观感与 Finder 跨应用拖放仍有缺口，详见[实机验收](#实机验收)。

### S5 · 12 月 23 日 01:12　按第一阶段交付

- 已更新[试用与回退](25-release-tryout.md)、[公网反馈](28-public-session-feedback.md)、[项目首页](../README.md)与[文档索引](README.md)。现场只需补隐私屏、播放观感、跨应用拖放与单独授权的无账号配对。此前确认的项目无需重验。
- 01:12 早于 06:00，S4 仍有阻塞，按第二节 S5 条件直接交付底盘包。未启动 U1，没有第二阶段包。S2 的 QML 文案和授权提示随底盘包交付。
- 复算 281 个构建输入，结果与终包相同。三份本轮发行包校验通过。Windows 当前版 `f4da4653b514`，可回退到 `91bff8161837`。Mac 先退出已登录的旧实例，再打开同版成品。
- 自建服务和 TURN 均在运行，实例公钥一致，公网管理路径仍为 404。已检查回退脚本可执行及语法，未执行线上回退。当前分支 `main` 仍为 `f601bb7`，无暂存、提交或推送。

### U1 · 12 月 23 日 08:58　共用主窗口交付

- 用户接手现场验收后单独启动。先在 `main` 提交 `391e47b`，确认工作区干净再迁移。未推送。原型、Windows 保护区、原生浮层与安装器源码均无改动。
- 共用配色、卡片、导航、会话卡和搜索栏。主窗口独立提供远程协助与连接体检，设置八标签等宽固定，窄窗两行。账号迁入设置，同账号设备自动列出。Windows 保留临时协助的本机确认。
- Mac 选择连接线路与默认视图时，按设备保存偏好。Windows 反向控制、Mac 被控、官方登录、分组、混音和在线更新仅提示开发中。U2、U3 另排。
- Mac 构建通过。`ctest -L offline` 3/3，`viewer_qml`、`viewer_noninteractive`、`viewer_transfer_isolated` 3/3。导航校验 288 项，修正英文侧栏截断、弹窗焦点和未发出协助请求时提前跳页。
- Windows `windows_workspace_model`、`windows_workspace_qml` 2/2。另以隔离服务执行 `check_saved_login.py` 验证双端登录、服务失联恢复与主动退出，`check_workspace_account.py` 验证临时协助拒绝与接受，均通过。
- 交付后仅补测选择器。隔离的 `view-control` 五次会话通过，覆盖拒绝后保持登录、手选局域网、两条线路权限分离、仅观看与控制及自动重连。已看双端 Qt 实际离屏渲染的深浅色、展开卡片与窄窗标签。未在日常会话中替用户完成新版连接。
- `check_packages.py --inspect-release` 通过。两版各 7/7 校验通过，U1 清单 SHA-256 为 `b577c58632ce9a8da3ea6cb11795aae9b1c80d2afccc64d2aef689275922a5b8`。复用底盘服务端包，保留独立底盘和历史回退包。
- Windows 开发机已由 `f4da4653b514` 升级到 `610ebc03ab25`，复查服务 Running、工作台 Ready、身份匹配。Mac 保留原进程。现场结果按[两轮合并验收单](25-release-tryout.md)回填。
