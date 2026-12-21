# Codex 自主开发与高效测试交接书（阶段 B → A → C）

**2026-12-20 · v1.0 · 已由用户前置授权 · 配合 `docs/18-product-reset-and-roadmap.md` 执行**

本文件是交给 Codex 自主推进 **阶段 B（底层止血）→ 阶段 A（配对/权限/界面大减负与 Dock 开始菜单）→ 阶段 C（Windows 安装版系统服务）** 的工程执行与测试规范。

---

## 一、前置授权与不可碰触的安全红线

用户已在启动前一次性确认授权，允许 Codex 以**高自治、少打断**的方式连续迭代开发与测试：

- **已授权范围**：
  - 在 `codex/zephpane-round5`（或基于其创建的有序分支）上持续编码、重构、增量构建并运行自动化与双机实测；
  - 在阶段 C 于 Windows 测试机安装、启停、调试并卸载 Zephpane 系统服务与签名测试证书；
  - 自主重构 `endpoints/`、`session-core/`、`server/` 以达成 `docs/18-product-reset-and-roadmap.md` 的产品目标。
- **不可碰触的红线**：
  1. **保留回退底线**：不得删除或覆盖 `dist/phase1-7fb30e09244c`；在新候选通过完整 L2 门禁前，不得将试用入口替换为未验证版本。
  2. **保护宿主机环境**：不得破坏既有 `ssh win` 转发通道、系统 `PATH`、日常个人账号数据与已有服务器正常服务；阶段 C 安装的系统服务必须配套一键干净卸载脚本并在收尾/回退验证。
  3. **守住安全底线**：阶段 A 简化的是个人设备交互摩擦，底层 Ed25519 设备绑定、DTLS 指纹校验、临时协助权限隔离、以及“不降级 UAC / 不自动批准 / 排除 Agent 提权”的红线不可放宽。
  4. **何时停下来找用户**：仅在遇到必须人工介入的节点时暂停（如需要物理键鼠实体手感验收、真实校园网/异网测试、机器失联无法远程恢复、或产出最终候选包请用户拍板替换试用版）。

---

## 二、“目标锁定、方案参考、自主择优”协作规则

> **重要说明**：本文件第四节给出的根因判断与技术方案，是前期静态源码审查结合 `docs/17-project-brief.md` 实测数据得出的**参考方案**，**不是要求 Codex 盲从的死命令**。

执行每一项任务时，请遵循以下双脑融合工作法：
1. **目标与体验红线固定**：严格遵守 `docs/18-product-reset-and-roadmap.md` 的产品行为与验收标准。
2. **先独立思考与验证**：动手改代码前，先结合最新源码和实机/单机数据做出你自己的独立诊断与设计。
3. **择优或融合落地**：对比本文参考方案与你自己的方案——
   - 若参考方案更直接准确，采纳之；
   - 若你的方案更简洁、侵入性更小或更稳妥，优先用你的方案；
   - 若两边各有优势（例如一边的状态机设计 + 另一边的底层机制），直接融合采用。
4. **简明记录取舍**：在提交说明或阶段小结里用 3–5 句话写清最终方案与取舍依据，不写冗长流水账。

---

## 三、测试提速规范：L0 / L1 / L2 三层金字塔

前五轮开发进度偏慢的主要原因是**每次小改动都拉双机全量重编译、完整打包并跑超长滚动测试**，且把大量本可在单机秒级复现的时序/逻辑问题拖到真机上碰运气。后续严格按三层测试分层执行：

| 层级 | 触发时机 | 执行方式与耗时上限 | 明确禁止 |
| :--- | :--- | :--- | :--- |
| **L0 · 秒级单机闭环** | 每次代码修改后立即跑 | 仅增量编译受影响的单个 target（如 `ninja -C build/mac viewer_test`、`cargo test -p ...`），用确定性单测、延迟注入、模拟回放验证（**目标 10～60 秒**） | **禁止在 L0 阶段触发双机构建、`windeployqt`、`package-mac`/`package-win` 或长滚动实测** |
| **L1 · 分钟级双机增量冒烟** | 一个子任务/一组修复在 L0 全绿后跑 1 次 | Windows/Mac 仅增量编译并覆盖测试目录中的改动可执行文件（跳过 DMG/ZIP 打包）；只跑受影响场景的短样本（如 3 段短滚动、1 次配对直连、关键回归，**目标 2～5 分钟**） | 禁止每改 10 行代码就跑一次完整 12 段 × 240 格滚动或 30 分钟前台 |
| **L2 · 发版冻结门禁** | 整个阶段完成、准备产出新试用包时跑 1 次 | 全量 `build-mac` / `build-win` + 完整双端打包 + 2 轮 LAN 12 段滚动 + 强制中继 12 段 + 60 分钟连续前台 + `zephpane-check` 离线包核验 | 不允许跳过 L2 门禁直接宣称可替换 `09244c` |

### 四条反磨蹭工程纪律
1. **先复现再修改，单机优先**：修 Bug 前先在 L0 写出能稳定复现旧 Bug 的最小用例；未复现前不盲改。
2. **复用现有校验脚本**：优先复用 `tests/e2e/check_trusted_live.py`、`check_account_live.py`、`check_desktop_return.py`、`check_pointer.py` 等现成脚本，除非缺关键观测维度，否则不新造大型一次性分析脚本。
3. **调参快速止损**：性能实验每次只改 **1 个变量**，采用交替顺序跑 **最多 2 轮对照**；无稳定可重复收益（或损伤静止小字清晰度）立即回退，不死磕。
4. **文档精简**：开发过程记录只留关键版本、数据表、失败反例与结论，不重复抄写已有背景。

---

## 四、分阶段任务与参考技术方案

### 阶段 B：底层手感与稳定性止血

#### B1. 根治 Z01（同一次唤回出现额外激活）
- **已知现场**：`36d58c` 在 `lan13` 中 Op 13 已获 Windows 回执，160 ms 时日志 `key=0 active=0`，随后发出多余的 Op 19 导致双端 7 次激活（正常 6 次），`check_trusted_live.py` 报 `wrong input sequence`。
- **参考分析与方案**：
  - 代码定位：`endpoints/macos/viewer/Agent.mm:2626-2638` 与 `2949-2974`。收到 `activate` 后设置裸布尔 `confirmingActivation = !NSApp.active`，并在 `dispatch_after(160 ms)` 无条件清零；若 AppKit 真正交付 `applicationDidBecomeActive:` 晚于 160 ms，清零后滞后回调就会穿透 `2634` 行再次调用 `[self focus:NSApp.keyWindow]` 发出二次激活。
  - 参考做法：用显式状态机 `ActivationIntent { intentId, targetId, epoch, op, source, state: Pending|Confirmed|Cancelled }` 替换裸布尔 + 固定 160 ms 清零：
    - 远端回执发起的本地激活进入 `Pending(op)`，不靠固定超时清除抑制；
    - `applicationDidBecomeActive:` 命中相符 `Pending` 意图且期间无新用户事件时，转为 `Confirmed` 且**不再向远端重发 `focus:`**；
    - 真实用户事件（`mouseDown:` / Dock 切窗 / `applicationShouldHandleReopen`）新建意图并作废旧意图；
    - 改选其他窗口、隐藏、最小化、窗口关闭、进入暂停/`clickToResume` 时立即将原意图置 `Cancelled`。
  - **L0 必做**：先核查 `lan13` 原始日志排除其他触发源；随后在 Mac 单机编写回调延迟注入单测（覆盖 159 / 160 / 161 / 300 ms、激活被拒、中途改选 B、真实二次点击），先让旧逻辑稳定失败，再让新逻辑全绿。

#### B2. 攻克 Z04（停手后最后一格慢，~303 ms）
- **已知现场**：`lan13` 第 1 段单窗末格，回执仅 13.3 ms，但回执到画面分发长达 **277.0 ms**，且最后可见发送统计早于该输入。
- **参考分析与方案**：
  - 代码定位 ①：`endpoints/windows/host/mf-encoder.cpp:274-277` 的 `wait(wantsInput=false)` 在 `pending.size() < 4` 且超过 16 ms 无输出时提前返回。若硬件 MFT 内部缓冲攒了 1–2 帧，停手后 WGC 停止出帧，最后那一格就会卡在编码器里出不来。
  - 代码定位 ②：`endpoints/windows/host/main.cpp:2506-2511` + `session-core/native/frame-pacing.h:120-135` 中 `afterInput` 的 160 ms 快速补发仅对 `peer.nonLocalUdp()` 生效，**LAN 上为 false**，导致末帧若被丢/滞留只能干等到无损静帧刷新或 700 ms `videoRepeatDelay`。
  - 参考做法：先加轻量计数观测每次 `Encode()` 结束时的 `pending.size()` 以及停手后 WGC 末帧、`peer.push`、`peer.repeat`、`detail` 的精确时间线；若是 MFT 滞留，验证输入空窗短超时冲刷/补发或设置编码器零延迟输出属性；若是 LAN 缺少短补发，合理放开有界末帧确认（严禁重发滚轮制造变化，且静止小字误差不退化）。

#### B3. 定位并止血 Z03（整屏/单窗偶发秒级积压，如 `lan10` 第 6 段 1,379 ms）
- **已知现场**：同一构建 `09244c` 同网直连，`lan10` 第 6 段 P95 = 1,379 ms、FPS = 4.5、RTP 每包排队 1,099 ms、`targetBitrate` 崩塌至 378 kbps，且**连带把控制回执 P95 从 15 ms 拖高到 91 ms**（`r5wan19` 第 5 段甚至达 486 ms）。
- **参考分析与方案**：
  - 代码定位：`endpoints/windows/host/mf-encoder.cpp:131,393,408-413`。MFT 设了 CBR 但未设 VBV 缓冲/峰值码率上限，且 `SetRates()` **未同步更新 `fps`**，`Encode()` 始终按初始 `fps` 写 `SetSampleDuration(10000000 / fps)`；当 `CapturePacing` 降到 8–15 fps 时，编码器仍按高帧率算单帧预算，极易造成单帧严重超发 → 塞满 WebRTC Pacer → GCC 误判拥塞把 `targetBitrate` 砸死到 378 kbps → 形成 4.5 FPS 死亡螺旋，并在 `MaxBundle` 下连带阻塞 SCTP 控制通道。
  - 参考做法：先记录 `SetRates` 实际返回值、每帧编码输出字节数与 `targetBitrate` 对比，在可控链路下证伪“编码超发 vs 无线抖动”；视证据修复 `SetRates` 动态帧率/码率同步、设置合理 VBV 上限、并在拥塞/排队飙升时优先保护控制通道与活动窗口（必要时丢弃未发送旧帧或软重置码控，同时守住静止文字清晰度）。

#### B4. 明确 Z05（每小时约 3 秒接收停顿）归因
- **参考做法**：在 Windows 临时接有线网（或同步抓取 `WLAN-AutoConfig` / `Dhcp-Client` 事件与接口计数）跑一次无 Zephpane 会话的 2.5 小时轻量 UDP 对照，确认是否为 Wi-Fi 3600s Rekey/后台扫描导致。如确属无线环境，产品侧重点做好 3 秒中断后的静默恢复（衔接阶段 A 的智能减负恢复）。

---

### 阶段 A：配对、权限、界面大减负与 Dock 开始菜单

按 `docs/18-product-reset-and-roadmap.md` 的 7 项 UX 决策完整落地：

1. **同账号「我的设备」直连改造**（涉及 `server/src/{device,session,http}.rs`、`session-core/src/service.rs`、`endpoints/macos/viewer/Pairing.cpp`、`endpoints/windows/host/{quick-account,quick-workspace,main}.cpp`）：
   - 同账号登录默认自动待命、自动加入「我的设备」、默认永久信任，去掉强制公钥人工审批与 30 天到期重签；
   - 保留 Windows 端「允许本机被控」总开关与设置中的可选安全锁（安全密码 / 每次确认）。
2. **纯局域网 6 位数字码 + 单点允许配对**（涉及 `session-core/src/identity.rs`、`Pairing.cpp`、`HostConsent.qml`、`quick-workspace.cpp`）：
   - Mac 点发现的电脑 → Windows 弹简洁卡片显示 6 位数字码和「允许」按钮（默认勾选长期记住）；
   - Mac 输 6 位码或 Windows 点「允许」二选一即可完成安全绑定，无需提前切记住开关或比对两段长十六进制串。
3. **「我的设备」默认权限全开 + 单一 AI Agent 开关**（涉及 `session-core/native/{policy,trust}.h`、`HostConsent.qml`、`HostTrust.qml`、`main.cpp`、`exchange.cpp`）：
   - 将「我的设备」预设升级为人类常用全能力（含剪贴板、声音、全盘/用户目录文件读写、高清融合、文档打开/写回、TCP 端口转发），解除个人目录与无人值守的互斥；
   - 在设备卡片/详情提供单一开关「允许 AI Agent 控制此电脑」；
   - 现有 19 项细粒度开关完整保留给「临时协助」与「高级限制」。
4. **日常防误触“智能减负”**（涉及 `session-core/native/policy.h`、`desktop-return.h`、`main.cpp`、`Viewer.cpp`、`Agent.mm`、`DocumentCenter.cpp`）：
   - 网络闪断恢复时若远端前台 HWND/实例未变且无本机接管，丢弃断网期旧输入后直接恢复可用，不再弹 `clickToResume` 逼点选；
   - 本机接管后允许 Mac 端主动点击目标窗口立即拿回控制（仅主动点「暂停」硬锁）；
   - 「我的设备」跨机粘贴与拖放文件跳过多层审查弹窗直接执行，冲突时自动保留冲突副本。
5. **5 入口极简 UI 瘦身**（涉及 `endpoints/ui/{Main,HostWindow,Dashboard,DataCenter,Preferences,HostAccess,HostConsent}.qml`）：
   - 一级侧边栏统一收敛为「设备 / 应用 / 文件 / AI Agent / 设置」5 项，低频子功能收入会话轻工具条或高级设置；
   - 保持 `qmllint --max-warnings 0` 零警告与浅色/深色悬停回归通过。
6. **Mac Dock 本地原生「Windows 开始菜单」**（涉及 `endpoints/macos/viewer/{Agent.mm,Library.cpp,Viewer.cpp,Activation.mm}`、`endpoints/windows/host/catalog.cpp`）：
   - Windows 端 `catalog.cpp` 补充读取当前用户开始菜单固定项/常用项清单，随应用目录与原图标同步；
   - Mac 融合模式下注册一个独立的「Windows 开始」Dock 代理图标，点击后在本地 **0 毫秒**弹出原生无边框开始菜单浮层（自动聚焦搜索框、支持中英文+拼音模糊搜启、展示固定项与全部应用、底部提供「整屏桌面 / 文件 / 主窗口 / 断开」入口）。
7. **顺手清理的高价值技术债**（不影响主节奏的前提下顺带收口）：
   - 将 `Viewer.cpp` 中同步执行 `codesign` 与 `waitForStarted(3000)` 移出 UI 线程（或缓存已签名代理），避免启动新窗口时卡顿；
   - 将 `server/src/http.rs` 中 PBKDF2 60 万轮计算与备份移出全局 `Mutex`（如 `spawn_blocking`），并给服务端敏感密钥引入 `zeroize` 与恒定时间摘要比对；
   - 评估清理或明确冻结 Windows 旧版 Win32 重复界面，避免双套 UI 同步维护负担。

---

### 阶段 C：Windows 安装版系统服务（锁屏解锁 + 原生 UAC + 管理员窗口）

- **参考架构**：
  1. 保留现有便携版 `ZephpaneHost.exe` 零侵入运行路径；
  2. 新增可选安装形态：**Session 0 `LocalSystem` Windows 服务**（如 `ZephpaneService`），监测当前活动控制台会话（`WTSGetActiveConsoleSessionId` / 会话切换通知），通过 `DuplicateTokenEx` + `SetTokenInformation(TokenSessionId)` + `CreateProcessAsUser` 在活动会话启动受限特权辅助进程；
  3. 辅助进程通过 `OpenInputDesktop` / `SetThreadDesktop` 追踪当前输入桌面（`Default` 与 `Winlogon` 安全桌面），切入 `Winlogon` 时采用 **DXGI Desktop Duplication**（`IDXGIOutputDuplication`）捕获真实锁屏/UAC 画面，并通过高完整性 `SendInput` 支持本人点击 UAC「否」「是」以及操控返回普通桌面后的管理员窗口；
  4. **严格安全边界**：安全桌面仅限受信任「我的设备」且由**本人操作**（自动禁用 AI Agent、只看、临时协助），不留存任何安全桌面截图或凭据，切回普通桌面后自动恢复原融合上下文；
  5. **安装与回退**：提供一键安装、状态检测、与完全卸载脚本（清服务、清计划任务/残留配置），在测试机完整验证“安装 → 锁屏/UAC/管理员窗口实测 → 卸载还原 → 便携版正常”。

---

## 五、可直接复制给 Codex 的启动提示词

```text
请先阅读 `docs/18-product-reset-and-roadmap.md` 和 `docs/19-codex-handoff.md`，以及当前分支 `codex/zephpane-round5` 的工作区状态。

我们已经完成了全项目复盘与产品重新定调，现在按 **阶段 B（底层止血）→ 阶段 A（配对/权限/界面大减负 + Dock 本地原生 Windows 开始菜单）→ 阶段 C（Windows 安装版系统服务）** 的顺序正式推进。

执行要求：
1. 你已获得前置授权，可以高自治地连续开发、重构、在测试机做增量联测，以及在阶段 C 安装和验证 Windows 系统服务（必须保留一键干净卸载，不破坏既有 SSH、系统 PATH、个人日常账号与 `dist/phase1-7fb30e09244c` 回退包）。
2. 严格执行 L0（秒级单机闭环）→ L1（分钟级双机增量冒烟）→ L2（阶段冻结打包门禁）三层测试规范，把 90% 的复现与回归压在 L0 单机完成，大幅提高开发与测试效率，不要每次小改都重跑完整打包或超长滚动。
3. `docs/19-codex-handoff.md` 中的技术分析仅作为参考方案：每个问题都请你先独立检查代码和实测数据，提出你的判断，并与参考方案对比择优或融合落地，在阶段汇报中简要说明取舍依据即可。
4. 现在请直接从 **阶段 B（B1 Z01 重复激活 → B2 Z04 末格延迟 → B3 Z03 整屏积压 → B4 Z05 对照）** 开始，先核对基线并在 L0 复现问题，再逐项修复与验证。
```
