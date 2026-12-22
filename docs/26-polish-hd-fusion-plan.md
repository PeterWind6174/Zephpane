# 体验精修与高清融合升级计划（Q1～Q5 · 系统弹窗 · 编码器逻辑 · 合盖重连 · 高清融合）

**2026-12-21 · v1.7 · 已由产品负责人确认 · 面向 Codex 连续自主执行（已开放 Computer Use）**

本计划承接当前工作区最新成果（`phase1-f8708d9b08f1`，基于 `main` 的 `7adbd43` 及 P1～P7 全部改动）。聚焦收口最新真机使用中发现的 5 项核心体验短板，并将 **「高清融合（HD Fusion）」** 打磨成可日常重度使用的招牌功能。

---

## 一、保护边界与工作纪律（开工前必读）

### 1. 只读保护区（严禁修改、删减或回退）
以下高权限与安全桌面代码已真机验收，**禁止修改或回退**（打包时原样编入）：
- `endpoints/windows/service/main.cpp`、`endpoints/windows/service/bridge-names.h`
- `endpoints/windows/host/system-bridge.h`、`endpoints/windows/host/system-bridge.cpp`
- `endpoints/windows/host/main.cpp` 中的 `serveSecureDesktop()`、`canElevateHuman()`、`bridgeElevatedInput()` 与 `WTS_SESSION_LOCK / UNLOCK` 放行逻辑
- `endpoints/windows/host/sharing.h` 中的 `elevatedInputHook()` 与 `lockBoundary` 逻辑

### 2. 明确保持不变的约束
- **不做虚拟麦克风**；Mac 声音输出继续交由 macOS 系统默认音频路由管理（仅补底层队列报错自动重建保护）。
- **Windows 通知气泡不打扰**：融合模式下不抓取、不转发 Windows 右下角系统通知气泡（Toast）。
- **主动断开 Windows 侧不锁屏**：无论用户主动断开还是 Mac 合盖断开，Windows 端均不锁屏、不做多余动作（正常恢复静音与布局状态即可）。
- **快捷键映射保持现状**：保持当前 Mac `⌘C/V` 习惯 + Windows 终端 `Ctrl+C` 中断行为。
- **保留历史安全回退包**：保留 `dist/phase1-7fb30e09244c` 与 `dist/phase1-5b274cf47025`；本轮不私自执行 `git commit` 或 `git push`。

### 3. 开发与验证纪律（80% 开发 / 20% 验证）
1. **高效批量开发**：完整写完当前里程碑的全部代码 → 一次性编译通过 → 集中做 1 次短平快验证找齐问题 → 下一轮集中修净。严禁新写彩色闪屏探针、超过 100 行的测试脚本、单次超过 3 分钟的测试或长时挂机压测。
2. **Computer Use 仅限真人视角走流程**：已开放 Computer Use 与 `ssh win` 全部开发测试权限，不要停下来请示常规操作；Computer Use 仅用于模拟真实用户走一遍实际操作流程，严禁机械循环。
3. **防卡死规则**：任何单点卡住超过 30 分钟，采用稳妥兜底方案落地并写明限制，立即推进下一项。
4. **汇报极简**：每完成一个里程碑输出 **≤ 12 行** 简报，同步把进度简记入本文「三、执行进度」。

---

## 二、五大里程碑（按 Q1 → Q5 推进）

### Q1 · 融合模式系统选择弹窗（「打开方式」`OpenWith.exe` 等）居中浮出
**问题根因**：[endpoints/windows/host/catalog.cpp](../endpoints/windows/host/catalog.cpp) 中两处过滤将 Win11 现代系统选择弹窗拦截：
- 第 454～456 行：`!s.owner && ((GWL_EXSTYLE & WS_EX_TOOLWINDOW) || GetWindowTextLengthW(h) == 0)` 直接跳过；
- 第 560～566 行：当 `owner` 为隐藏 Shell / 桌面辅助窗口（不在 `allowed` 中）时，将其作为孤儿临时窗删除。

**实施要求**：
1. **通用放行规则**（不只硬编码单个进程）：
   - 放行当前处于前台（或可见、可交互、非最小化、非 cloaked、尺寸 ≥ 120×80）的系统选择/模态对话框（覆盖 `OpenWith.exe`、`Shell_Dialog`、文件属性/报错/系统选择器等 Win11 现代 XAML 与经典 `#32770` 弹窗），即使它带 `WS_EX_TOOLWINDOW`、标题为空或挂靠在隐藏 Shell `owner` 下；
   - 严格排除任务栏、桌面、`WorkerW`、`Progman`、输入法候选窗、极小悬浮提示条以及 **Windows 右下角系统通知气泡（Toast）**（通知气泡继续屏蔽不打扰）。
2. **Mac 侧呈现体验（对齐 UAC 居中浮窗）**：
   - 无标题时补默认友好标题（如「打开方式」或程序名）；
   - 标记为独立系统浮窗（复用或对齐 `secureDialog` / floating popup 呈现风格）：在 Mac 上**居中置顶浮出、自动聚焦、可正常点选和按 `Esc` 取消、点完即消失、绝不在 Mac Dock 创建持久图标**。
3. **验证**：在融合模式下打开资源管理器触发「打开方式」弹窗（例如对无默认关联的临时测试文件右键「打开方式」或双击），确认 Mac 侧居中浮出、可点击取消或关闭且不修改用户文件关联、Dock 不留图标。

---

### Q2 · 编码器开箱默认 + 融合粘性硬编池 + 两级自定义弹窗
**目标**：装完即享最低延迟硬编；整屏与融合所有活跃窗口都丝滑不卡顿；用户自定义时软编给确认、不支持直接拦。

1. **开箱默认策略（延迟优先）**：
   - 修改 [session-core/native/video-policy.h](../session-core/native/video-policy.h) 与 [endpoints/windows/host/main.cpp](../endpoints/windows/host/main.cpp) 的 `preferredCodec()`：
     - **默认自动编码（`codec = "auto"`）**：SDR 画面下默认优先选用延迟最低、首帧最快的 **H.264 硬编（`HardwareAvc`）**，仅当目标屏幕开启 HDR 且双方支持 10-bit 硬编硬解时自动切 **HEVC 10-bit 硬编（`Hevc10`）**；若 H.264 硬编不可用再尝试 HEVC 硬编，最后兜底软件编码；
     - 默认画质参数保持：`4:2:0`、帧率自动（局域网 60 fps）、HDR 自动。
2. **融合模式「粘性硬编池」（零卡顿动态分配）**：
   - **去掉 `< 1080p` 强制降级 VP8 的限制**（`pixels >= 1920 * 1080`）：任何正常尺寸（如 ≥ 160×120）的融合窗口，只要在看/在操作，均优先分配硬编；
   - **放宽并发硬编池上限**：将 `inUse >= 2` 放宽至 **6 路**（若显卡驱动实际拒绝创建新硬编实例，再动态回退，不硬编码死卡 2 路）；
   - **粘性保留 + 仅回收静止后台窗**：已有硬编槽的窗口在切焦点时不释放；仅当槽位已满且新活跃窗口需要硬编时，才回收**最久未操作且画面静止的后台窗口**（将其平稳降至静止/VP8）；
   - **升级保留上一帧（Make-before-Break）**：Mac 端 `Agent.mm` 在窗口轨从软编升格为硬编或重协商期间，**保留上一帧已渲染画面直到新首帧到达**，杜绝黑屏闪烁；
   - 极小右键菜单/悬浮气泡继续使用零冷启延迟的 VP8，不占硬编槽位。
3. **用户自定义两级弹窗（事前/即时确认与拦截，不再静默降级或事后贴灰字）**：
   - 在 [endpoints/ui/VideoPanel.qml](../endpoints/ui/VideoPanel.qml)、[endpoints/macos/viewer/ViewerVideo.cpp](../endpoints/macos/viewer/ViewerVideo.cpp) 及快捷面板中统一实现：
     - **第一级：软编确认弹窗（「不支持硬件编码，将改用软件编码」）**
       - 触发条件：用户主动选择需要走软件编码的项（如 `4:2:2` / `4:4:4` 走 VP9 软编，或选了 `H.264` / `HEVC` 但当前双端缺少对应硬编/硬解能力）；
       - 交互：弹窗明确告知将改用软件编码及其延迟/帧率/CPU 影响，提供 **「继续使用软编」** 与 **「取消（恢复原设置）」** 两个按钮；点取消立即回退到原设置，不发送变更。
     - **第二级：不支持功能拦截弹窗（「当前不支持该功能」）**
       - 触发条件：用户主动选择当前环境或组合根本不可能生效的选项（如 Windows 屏幕未开 HDR 却强选「HDR 开启」、Mac 当前外接屏不支持 HDR/EDR 却强选「HDR 开启」、互斥组合如 `VP8 + HDR` / `VP8 + 4:4:4`、或完全无可用编解码器的组合）；
       - 交互：弹窗清晰说明具体原因与开启条件，**直接保持原有有效设置不被覆盖**，禁止界面停留在“勾选了却实际无效”的假状态。
4. **验证**：单测覆盖新默认策略、6 路粘性池与 LRU 回收逻辑；实机开 4 个融合窗口（含小窗口记事本/资源管理器）确认均走 H.264 硬编无降级、切窗零黑屏；分别触发软编确认弹窗（测取消与确认）和不支持拦截弹窗（如 SDR 屏强开 HDR）。

---

### Q3 · Mac 合盖自动断开 + 开盖自动静默重连 + 音频切设备兜底
1. **Mac 合盖断开 / 开盖重连**：
   - 在 [endpoints/macos/viewer/DesktopShell.mm](../endpoints/macos/viewer/DesktopShell.mm) 监听 `NSWorkspaceWillSleepNotification` 与 `NSWorkspaceDidWakeNotification`（并衔接 `Viewer`）：
     - **合盖 / 系统即将休眠**：若当前已连接「我的设备」，记录设备标识、视图模式（整屏 / 标准融合 / 高清融合）与自动重连标记，立即优雅断开会话（通知 Windows 正常结束会话、归还扬声器静音租约与高清布局状态，**Windows 侧绝不锁屏**）；
     - **开盖 / 系统唤醒**：延迟等待网络恢复（例如 1.5s 起步，在 20 秒窗口内按短退避重试），待局域网或账号路由就绪后自动静默重连回原设备与原视图；
     - **严格区分主动断开**：若用户是手动点击「断开」或退出应用，清除自动重连标记，开盖绝不误连；连接中途用户手动点取消也立即停止重试。
2. **Mac 音频输出跟随兜底**：
   - 在 [endpoints/macos/viewer/SoundCenter.cpp](../endpoints/macos/viewer/SoundCenter.cpp) 保持交给 macOS 系统默认音频路由管理，但增加一层防护：当切蓝牙耳机（如 AirPods）导致 `AudioQueueEnqueueBuffer` 失败或系统默认输出设备变更回调触发且播放停滞时，自动安全重建 `AudioQueue` 并无缝续播，不丢声音。
3. **验证**：编写/补充睡眠唤醒状态机单元测试（覆盖：已连我的设备休眠→记录并断开→唤醒重试重连；主动断开后唤醒不重连；临时协助不自动重连），以及 `SoundCenter` 队列重建单测。

---

### Q4 · 「高清融合（HD Fusion）」专项深度审计、修复与升级
**目标**：把高清融合真正打磨成产品核心创新点——窗口顺利迁入虚拟屏、虚拟屏自动按 Mac 匹配清晰分辨率与缩放倍数、Mac 端锐利自然呈现、断开后干净还原一切。

1. **虚拟屏分辨率与 DPI 缩放自动适配（带 100% 还原保障）**：
   - 仅操作用户选中的**虚拟副屏**（严禁改动 Windows 物理主屏）；
   - 进入高清融合时，Mac 侧上报当前屏幕逻辑尺寸与 Retina 缩放因子（如 2x），Windows 端按虚拟屏实际枚举支持的显示模式（`EnumDisplaySettingsExW`）与推荐 DPI 缩放（支持自动匹配或用户可选缩放档，如自动 / 150% / 200%），**自动调整虚拟屏分辨率与缩放**，使迁入窗口字迹锐利、尺寸与 Mac 视觉比例一致；
   - **改动前强制写入持久化还原快照**（原分辨率、原刷新率、原位置、原 DPI 缩放）：在**切回标准融合、正常断开、退出程序、异常断开超时或下次重启恢复**时 100% 自动还原虚拟屏原始参数。
2. **全面审查并修复窗口迁移兼容性（[endpoints/windows/host/layout.cpp](../endpoints/windows/host/layout.cpp)）**：
   - 审查并解决当前 `layout.cpp:558` 一刀切拒绝非 `Per-Monitor-Aware` 窗口导致大量常用软件迁不进去的问题：对可安全迁移的常见桌面应用（System-DPI-Aware / Unaware 等常规应用窗口）支持迁入并在迁移失败或不可用时精准单窗回退，而不是全部拒之门外；
   - 检查迁移后窗口的**拖边缩放、最大化与还原、所属模态对话框/打开方式/另存为弹窗跟随迁入、以及新建同应用二号窗口自动跟随**；
   - 检查虚拟屏拔出/停用或异常断线后，所有窗口能否可靠回到物理屏可见区域（绝不留在屏幕外找不回来）。
3. **「我的设备」一步直进高清融合**：
   - 去除 [endpoints/ui/Design.qml](../endpoints/ui/Design.qml) / [endpoints/macos/viewer/Fusion.cpp](../endpoints/macos/viewer/Fusion.cpp) 中“已记住高清融合重连却被迫退回标准融合、还需 Windows 本次再同意”的旧限制：已信任的「我的设备」选择高清融合并记住后，下次连接直接进入高清融合并自动迁窗；
   - 把高清融合与虚拟屏缩放选择做到清晰易发现（设备页视图选择 / 快捷面板 / 融合选择弹窗一致联动）。
4. **预留自研虚拟显示器演进接口**：
   - 把“探测虚拟屏、查询/切换模式、保存/还原显示配置”收敛到清晰的 `VirtualDisplay` 抽象层，在文档中写 1 小节简短备忘，方便后续无缝切换为 Zephpane 自研 IDD 虚拟显示器驱动。
5. **验证**：在真实 Windows 虚拟副屏上完整实测高清融合全流程：连入直进高清融合 → 虚拟屏分辨率/缩放自动生效 → 记事本/资源管理器/浏览器等窗口顺利迁入且 Mac 端字体清晰比例自然 → 拖边缩放与子弹窗正常 → 切回标准融合与断开连接后，虚拟屏参数与所有窗口位置 100% 还原。

---

### Q5 · 清理中间构建包 + 双端同版封包 + Computer Use 实机闭环验收
1. **清理冗余包并封包**：
   - 清理 `dist/` 中上一轮残留的 5 个中间过程目录（`phase1-253ca10ff423`、`phase1-26b92fc9160f`、`phase1-c29f24b3abd3`、`phase1-c7df6e78471e`、`phase1-e27dd2fe52d3`），保留 `phase1-7fb30e09244c`、`phase1-5b274cf47025`（历史回退）与本轮新终包 `dist/<新构建号>/`；
   - 产出同构建号成品：Mac（签名 `.app` / `.dmg` / `.zip`）、Windows（`ZephpaneSetup-<新构建号>.exe` + 便携 ZIP）、Server 部署包与 `SHA256SUMS`，并在 Windows 开发机升级至新版。
2. **1 次 Computer Use 真人全流程走查（≤ 15 分钟）**：
   - ① 融合模式触发「打开方式」弹窗 → 居中浮出、不进 Dock、点取消正常退出；
   - ② 开 4 个融合窗口验证默认 H.264 硬编无降级、切窗不黑屏；触发软编确认弹窗（测取消与继续）和不支持功能拦截弹窗（如 SDR 屏强开 HDR）；
   - ③ 真实虚拟屏走完高清融合（自动调虚拟屏清晰分辨率/缩放 → 迁窗 → 拖边与清晰度检查 → 断开还原虚拟屏与窗口位置）；
   - ④ 核实合盖/开盖状态机与音频正常，确认只读保护区（UAC 居中浮窗 / 锁屏解锁）无回归。
3. **收口文档**：
   - 更新 `README.md`、`docs/README.md`、本计划「三、执行进度」，并将 `docs/25-release-tryout.md` 更新指向最新终包与本轮新增试用项（保持 ≤ 1 页纸）。

---

## 三、执行进度

### Q1 · 系统选择器

- Windows 分类检查窗口类、真实进程、可见性、交互状态和尺寸，保留应用排除规则。为合格的无标题工具窗、隐藏 Shell 所属选择器增加独立标志，过滤任务栏、桌面、输入法和通知。
- Mac 使用无 Dock 图标的辅助进程居中浮出，仅跟随当前 Windows 前台选择器。窗口关闭后收回代理，不保存为普通应用布局。
- 双端增量构建 `phase1-9cae0871d399` 成功。Windows `host_test` 与 Mac `viewer_test systemChooserRouting fusionPlacement smartHandoff cursorOwnership` 通过。实际文件选择器留到 Q5。

### Q2 · 画质和换轨

- 自动 SDR 优先 H.264，自动 HDR 双端支持时选择 HEVC Main10，默认 4:2:0、局域网 UDP 自动 60 fps。六个硬编名额跨焦点保留，满时仅活跃窗口可替换最久未操作的静止后台窗。驱动拒绝时按实际结果回退。
- Mac 同源同几何换轨保留上帧、暂停旧输入。设置和菜单栏共用预检。不支持的组合保留原值，软件路径需确认。确认后重验会话。
- 双端 `phase1-9c99cbb0be6f` 编译通过。双端 `policy_test`、Mac `viewport_test` 和画质等 4 个模型用例通过。Windows 离屏测试初次缺字体，为测试进程指定系统字体目录后 `win_workspace_test navigation` 通过 216 组布局检查。四路并发留到 Q5。

### Q3 · 睡眠恢复与声音

- 睡眠时正常发出会话结束消息，只在内存保留已确认的个人设备、原视图与授权范围。唤醒 1.5 秒后开始核验，20 秒内仅重试网络未就绪或未收到答复。手动断开、取消、临时协助、撤销授权不会续连。
- 默认输出由 macOS 管理。队列入队出错或回调停滞时，在回调外限次重建，保留音量和接收通道，持续失败时结束声音并归还静音租约。
- Mac `phase1-12537af02b1d` 编译通过。`viewer_test sleepIntent desktopReconnectProtocol retryReceipt desktopReconnectGuards pictureDecisions` 通过。沙盒内无法访问输出，沙盒外零增益 `silentOutput` 通过实际队列消费与故障重建。物理合盖及蓝牙切换未代测。

### Q4 · 高清融合和显示还原

- 新增 `VirtualDisplay`。按 Mac 逻辑尺寸和屏幕倍率选择虚拟副屏已有模式，支持自动、150%、200%。写入本机受保护的还原记录后才允许改动。核对设备路径、主屏状态和独立输出，无法可靠还原时保留显示配置。退出、断线超时、崩溃守护及启动恢复共用记录。
- 支持普通系统 DPI 和非 DPI 感知窗口逐窗迁移，修正拖边和最大化还原，跟随所属弹窗、新窗口。个人设备记住副屏身份与缩放，设备页和菜单栏复用选择，仅观看不覆盖偏好。
- 双端编译 `phase1-5cfd13785112`。Windows `host_test`、`layout_recovery_test`，Mac `hdChoice accountViews fusionPlacement sleepIntent deviceHome`、`viewport_test` 通过。离屏 `workspace` 找到语言切换时的旧画质按钮空引用，修复后通过。实屏切换及恢复留到 Q5。

#### 自研 IDD 演进备忘

当前仅识别独立的 Zako 和 GameViewer 虚拟副屏。后续 IDD 应提供持久设备标识、受支持的模式和就绪通知，接入 `VirtualDisplay` 的发现、规划、应用和还原接口。先恢复窗口再回收临时显示器，保留现有日志和断线守护。分辨率使用 [Windows 单屏模式接口](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-changedisplaysettingsexw)。[单屏 DPI 相对档位](https://github.com/lihas/windows-DPI-scaling-sample) 依赖未公开的兼容接口，只有范围、当前读值与有效 DPI 一致时才启用，拒绝全局缩放和注册表替代写入。

### Q5 · 封包与真机补测

- 交付 [phase1-e7b8490f76d4](../dist/phase1-e7b8490f76d4/)，含开发签名 Mac 应用、DMG、ZIP，Windows 安装 EXE、便携 ZIP，两种服务端包与[校验清单](../dist/phase1-e7b8490f76d4/SHA256SUMS)。清理指定五包，保留两套回退。基线 f8708d9b08f1 和走查版 27d6735b4ce6 存于 `build/round26/`。
- Mac 控制 Windows 11。首次走查受工具超时中断，经允许按 10 分钟上限只补剩余项目。走查版 `27d6735b4ce6` 经局域网直连，重连首帧 1.245 秒，控制超时 0 次。打开了记事本、资源管理器、画图和计算器，未能证实四路持续硬编、切窗全程无黑屏。
- 实见 H.264 硬编、4:4:4 取消保留 4:2:0、确认启用 VP9，强开 HDR 被 SDR 屏拦截。虚拟屏 3024×1890 的缩放从 150% 调至 200%，拖边、断开、免确认直进高清及切回 150% 已见。主屏保持 2560×1440。退出后 Windows 静音从 1 回到 0。
- 修正 Mac 代理可选字段为空导致的崩溃。实机整屏能看到「打开方式」，融合漏窗。终包补查[常规枚举](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-enumwindows)以外的前台选择器、由桌面持有的窗口与应用框架子窗口。
- 针对 VP8 回退和两个窗口还原后约半尺寸，限制误判并允许一次空闲重试，在恢复副屏后重新核对窗口实际边界与 [DPI 变化](https://learn.microsoft.com/en-us/windows/win32/hidpi/wm-dpichanged)。这三项修改后只做无界面验证，未再占用桌面。
- 终包双端增量构建和 `policy_test`、`layout_recovery_test` 通过。Windows `host_test`，Mac `viewer_test` 11 项及 `viewport_test` 通过。双端包内容、Mac 签名及 7 项摘要校验通过，安装版本与载荷一致，Windows 工作台 `Ready`，上个安装版本保留为 `27d6735b4ce6`。
- 保护区逐段比对无改动。物理合盖、蓝牙切换、真实 UAC / 锁屏和意外断线时的显示恢复未重走。详见[试用指南](25-release-tryout.md)。

### Q5 · 终包实机复验（2026-12-21）

- 双端 `phase1-e7b8490f76d4`，Mac 控制 Windows 11，局域网 UDP。用 Computer Use 在标准融合、高清融合和整屏间切换。曾出现控制接口超时，未连续观察到每次切窗的过渡画面。
- **四窗硬编通过**。标准融合下 `nvidia-smi encodersessions -i 0` 在同一个 ZephpaneHost 进程两次读到 4 个独立 H.264 会话。最终记事本、资源管理器、画图、计算器编码尺寸分别为 950×508、512×414、2034×1146、322×534。Mac 逐窗显示 H.264 和 MediaFoundation → VideoToolbox。高清时见 H.264 与 H.265 混用，不能据此判断各路 HDR 状态。
- **高清部分通过**。物理主屏保持 2560×1440 / 100%，Zako 副屏 3024×1890 从 150% 到 200%。资源管理器由 1028×829 拖宽至 1190×829。主动断开后副屏缩放还原，重连无需 Windows 确认并直进 200% 高清，切回标准后副屏再回 150%。
- **窗口还原未通过**。上述流程后记事本 950×507、画图 2034×1145、计算器 322×534 与基线一致。资源管理器从 511×413 变为 249×236，Mac 画面和显卡均确认。手动拖边并切整屏再回融合后确认回到 511×413。不能将手动结果计为自动还原。未逐窗核实坐标，未实测异常断线。
- **Computer Use 走查受阻**。用无关联文件尝试双击。先见「Windows 暂未切换窗口」，临时桌面提示「组合点击未发送」，后见「已交还操作，请重新点击目标」。UU 对照时远端画面恢复更新。未确认文件被选中，Windows 采样未见 OpenWith 或 PickerHost，无法据此判断真实选择框会否漏抓。后续人工验收见下文。
- Mac 离屏运行 `activation_intent_test`、`foreground_change_test`、`selection_input_test`、`layout_recovery_test` 和 `viewer_test inputStatusAndPause desktopReturnGuards systemChooserRouting` 均通过。未完成物理合盖、蓝牙、真实 UAC 和锁屏解锁复验。
- 收尾时 Mac 新版设备页显示标准融合、未连接。Windows 服务 `Running`、工作台 `Ready`，显卡编码会话为 0，`win_audio_test --status` 返回 `mute=0`，未见待还原布局文件。验证文件已清理，未设置默认打开程序。

### Q5 · 用户人工验收（2026-12-21）

- 用户确认 Mac 控制 Windows 11 的三组验收均通过，分别为融合模式「打开方式」、合盖与蓝牙音频及开盖重连、UAC 取消与锁屏解锁返回融合。本轮人工清单已完成。
- 高清融合切回标准后资源管理器缩小仍待修复。此前走查中的前台激活异常单独跟踪，触发条件尚未确定。
