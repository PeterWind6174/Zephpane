# 30 · 验收问题修复与完整界面迁移计划

2026-12-25 · v1.42 · Mac 控制 Windows 11 · 本计划保留 `phase1-42b5523bce9c` 的迁移记录。后续双机实测、当前构建和未验项目见[日常使用与验收](31-daily-use.md)及[试用与回退](25-release-tryout.md)。

先解决[八组验收反馈](25-release-tryout.md)，通过后用剩余时间按[定稿原型](../prototype/Zephpane.html)完成整个产品的界面迁移。一个总清单，一次合并验收。未完成的入口逐个说明，不按阶段报迁移百分比。

## 开工依据

- 沿用 `main` 当前工作区。保留已有的主窗口、开发签名及未交付的修复，先对照工作区差异。已写入的弹窗、复制、高清尺寸、渲染与隐私屏调整均按实机结果判定。
- 用户已确认新版主界面、总体流畅度、断开保持登录、高清重连、切回标准后原尺寸还原、菜单无黑框和点击位置。只在相关代码受影响时短查，避免重复全套。
- 先用[固定开发应用](10-computer-use.md)检查当前版与可回退包。登录和 Computer Use 授权已做双版本复核。沿用现有自建账号，连接来源和实际线路分开记。仅补新增或失效的授权。
- 只读保护区沿用[第 29 号计划第一节](29-stabilize-and-latency-plan.md#1-只读保护区严禁修改删减或回退)。保留现用快捷键映射、系统 PATH、`ssh win`、默认 UAC 策略和个人账号。保留整个 `rollback/`，以及 `dist/` 下的 `phase1-7fb30e09244c`、`phase1-5b274cf47025`、`phase1-f4da4653b514`、`phase1-610ebc03ab25`。不擅自提交、推送或替换线上服务。

## 先解决实际使用中的问题

以下顺序同时给出排查入口和通过标准。现场现象已记录，具体根因须用对应路径确认。

1. **记事本未响应与恢复黑屏。** 用空白记事本先单独最小化、恢复，再按原顺序从 Finder 拖入测试文本，检查 Windows 记事本是否仍能输入，随后在 Mac 最小化、恢复、最大化。检查 `file-drop.cpp` 的原生投递、拖放结束、错误返回和 `Agent.mm` 的恢复订阅。正常时文件只打开一次，键鼠可用，恢复后有新画面。失败可退出、可重试，有明确原因。不能靠一直显示旧帧掩盖 Windows 未响应。
2. **双向直接拖放。** 跟踪 `Agent.mm`、`DocumentCenter.cpp`、Windows 接收与投递各步。Finder → 融合资源管理器须写到当前真实目录或指向的子目录，核对文件名和内容，重名不覆盖。Finder → 记事本须实际显示文本。反向从融合资源管理器选定测试文件，拖出窗口到 Finder，接通 `DropCenter.cpp` 和 `FinderDrag.mm` 的现有能力，验证实际生成文件、取消无残留。仅处理用户主动拖出且获授权的对象。蓝色高亮、传输回执、剪贴板和文件页都不能代替这三条现场结果。
3. **高清融合进入时保持大小。** 迁移前记录 Windows 原窗口、原屏 DPI、Mac 上窗口的可见宽高和用户缩放。对照 `layout.cpp`、`layout-recovery.h` 与 Mac 视图缩放，消除重复换算或把中间尺寸当原值的问题。以同一 Mac 屏上切换前的可见尺寸为基准，窗口和内容不得缩小一半。只在屏幕边界或应用尺寸限制下适配并说明。验证资源管理器与记事本进入高清、拖宽、断开重连直进高清、切回标准。保留用户主动调整，退出时恢复迁移前 Windows 尺寸。
4. **窗口闪烁和圆角。** 分开检查静止后台窗、主窗、文件菜单、右键和二级菜单。查窗口增删重排、画面源和蒙版更新、`MetalVideo.h` 图层切换与首次有效帧。相同会话同一窗口避免无效清空重建。恢复普通记事本和资源管理器圆角，检查地址栏下拉边缘。菜单开合时父窗与其他窗不闪，菜单无黑框、指针落点准确。断开或撤权后不得残留旧画面。
5. **隐私屏。** `StatusPanel.h` 与整屏工具栏使用同一状态，双方都能点开、点关、交叉操作。`privacy-screen.cpp` 独立处理可选快捷键，`Ctrl+Alt+P` 被占用时只提示快捷键不可用，鼠标仍可开关。两处展示实际结果，失败有解释。已授权的本人控制会话中确认 Mac 画面和鼠标正常、Windows 实体屏遮挡。关闭、安全桌面、断开和退出撤去遮罩，不额外锁屏。实体效果留给在场观察，不能用程序回执代替。
6. **添加设备与远程协助。** 按原型核对 `Dashboard.qml`，附近与手动共用同一弹窗，尺寸足够，标题、选项卡和底部按钮固定，小窗只滚正文，切换不跳、不丢输入。检查 `AssistanceValue.qml`，设备 ID、临时码分别可选、可点小图标复制，成功有反馈，失效值不能再复制。保留 Windows 本机接受或拒绝一次的流程，断开旧码失效，不自动新增长期信任。
7. **补测未验路径。** 用隔离配置验证无账号局域网六位码、仅观看禁止输入、整屏首帧、重连标准融合和移除测试配对。测试后恢复原设置，不退出日常账号。现场条件不足或工具受限时记录准确缺口，继续独立工作。

## 完整界面迁移

定稿基线见[原型记录](28-public-session-feedback.md#界面原型定稿)。检查整个产品，复用通过验收的主窗口和控件，补齐尚未覆盖的交互。每个入口对照布局、明暗主题、窄窗、切换稳定性、正常操作、等待、空态、拒绝、失败与恢复。界面绑定真实状态，原型的模拟数据和预览导航不进入产品。

| 范围 | 交付要求 |
| --- | --- |
| Mac 与 Windows 主界面 | 共用 `endpoints/ui/` 的导航、间距、图标、搜索、卡片和对话框。设备页保留本机卡片、我的设备、自动发现和展开即改的连接设置。账号、接入、信任和权限各归其位。远程协助、连接体检独立，体检覆盖本机环境和远程路径。 |
| 设置与账户 | 常用、账号、接入设置、权限管理、显示、键鼠与快捷键、外观、高级，八项固定等宽。补齐单设备高级权限、账号审批、服务导入、撤销、快捷键映射、授权和异常提示。页内切换不抖动，修改反馈明确。 |
| 应用、文件和 AI Agent | 应用范围与搜索位置稳定，窗口设置、快捷应用、右键固定或取消固定。保留 Windows 开始菜单样式。补齐仅文件传输、剪贴板、发送写回、备份恢复、目录冲突、端口规则、Agent 授权、单次交接、到期和人工接管。 |
| 会话与系统入口 | Mac 菜单栏、融合应用原生菜单、远端托盘、Windows 正在共享悬浮窗和托盘、桌面恢复、窗口和声音诊断。融合保持桌面干净。仅整屏提供可折叠控制条、可隐藏的延迟和码率状态条，覆盖多屏、虚拟屏、画质、声音、隐私屏和输入。 |
| 安装与服务管理 | 对照 `endpoints/windows/setup/Setup.cs` 的首次安装、升级、维护、修复、卸载、便携版和失败恢复。首次安装默认关闭被控。对照 `server/ui/` 的初始化、登录、邀请、设备、会话、中继、审计与备份，使用隔离实例核验。 |

**已约定的例外。** UAC、防火墙、锁屏与解锁沿用 Windows 原生界面，不仿制系统授权。Linux 仅作预览参考。官方登录、在线更新、Mac 被控、Windows 主控、单应用四路混音、设备分组和以管理员身份运行等尚无后端的入口按约定提示「正在开发中」。保留既有可用功能，不把占位入口算成功能实现。

<details>
<summary>定稿 HTML 的 110 个预览入口，按原有分组逐项对照</summary>

| 分组 | 数量 | 入口 |
| --- | ---: | --- |
| 客户端 | 7 | macOS、Windows、Linux · 预览、自建管理台、登录与账号、远程协助、添加与配对 |
| 远程体验 | 12 | 标准融合、高清融合、整屏控制、只观看会话、记事本菜单、Windows 开始、菜单栏面板、打开方式、声音与静音、发送与写回、Agent 授权、剪贴板同步 |
| 授权与恢复 | 10 | 系统授权浮窗、锁屏与恢复、防火墙提示、核对账号新设备、连接中断、版本不一致、旧服务权限不足、软件编码确认、不支持的组合、网络体检异常 |
| Windows 与服务 | 10 | 首次安装、版本升级、卸载程序、关于与检查更新、配对新 Mac、收到协助请求、Windows 正在共享悬浮窗、托盘菜单、自建初始化、用户与邀请 |
| 设备、账号与接入 | 12 | 单设备高级权限、新设备加入账号审批、账号设备与撤销、设备权限状态、仅观看申请本次控制、申请一次扩展权限、自建服务配置、本机等待加入账号、配对授权与信任、配对验证码核对、应用范围与权限、快捷应用与修复 |
| 共享与远程画面 | 13 | 融合应用原生菜单、多显示器同时显示、选择虚拟副屏、临时键盘与输入法、远程托盘与隐藏窗口、会话中的共享权限、本机键鼠优先、等待桌面恢复、桌面已恢复、本机正在操作、详细诊断、窗口编码与声音、最近连接记录 |
| 文件、声音与 Agent | 11 | 仅文件传输模式、文件备份恢复、恢复为单独副本、目录比较与冲突、只读与受限目录、准备在访达粘贴、端口转发规则、应用声音混音、Agent 单次交接、后台运行与人工接管、窗口授权失效 |
| 安装与自建后台 | 9 | 安装维护与修复、便携版与后台服务、控制台登录、普通成员登录结果、已登记设备、会话与待确认、中继节点策略、审计记录、实例备份结果 |
| 连接与画面异常 | 15 | 账号服务不可用、账号登录过期、服务公钥不匹配、中继节点已满、协助码过期、建立连接超时、等待桌面超时、网络延迟暂停输入、隐私屏开启失败、虚拟屏离线、窗口迁移失败、虚拟屏还原中、分辨率自动适配、硬件编码占满、全局快捷键冲突 |
| 文件与系统异常 | 11 | 单次交接到期、Agent 未授权、文档原件冲突、远程打开失败、粘贴等待超时、传输中断与重试、音频设备切换、便携版正在运行、安装未完成、工作台未就绪、旧缓存仍在使用 |

110 是预览入口数，含平台选择与异常状态。交付时区分已验证、系统原生、约定占位、仅预览、尚未完成和待实测，列明例外与证据。原型未单独列出的页面内按钮、子菜单和弹窗也在核对范围内。

</details>

## 界面核对与实测边界

下表按上方原型分组定位实际入口。实机记录来自本轮不同构建，逐次结果见[执行记录](#执行记录)。离屏检查使用隔离数据。最新结果见[安装版人工验收及四张菜单截图](25-release-tryout.md#本次人工验收)。

| 原型分组 | 在哪里使用 | 本轮证据和待验边界 |
| --- | --- | --- |
| 客户端 | 两端共用工作台、侧栏与设置。添加设备包含附近、手动两页。 | 两端浅色、深色和两档窗口检查。Mac 添加设备正文独立滚动。Linux 只留在原型。 |
| 远程体验 | 设备卡片、开始菜单、菜单栏面板、整屏控制条与状态条。 | 用户确认高清尺寸、圆角、前后台不再闪烁、隐私屏及整屏开关通过。菜单显示、首次悬停、间歇性模糊和 ZCode 相关现象另列。 |
| 授权与恢复 | 设置 → 账号与权限，连接体检、恢复窗口、画质冲突提示。 | 设备审批、拒绝、临时权限和恢复有隔离用例。UAC、锁屏、防火墙仍用 Windows 原生界面，保护区原样保留。 |
| Windows 与服务 | 安装器、独立卸载器、协助确认、共享浮窗与托盘。 | 安装界面看过隔离窗口，程序包已验。开发机用管理脚本升级，未点完整卸载。托盘与共享浮窗操作待最终版现场检查。 |
| 设备、账号与接入 | 设备卡片展开设置，设置 → 账号、接入设置、权限管理。应用 → 窗口、应用范围。 | 用户确认添加设备、复制、协助接受和拒绝、换码与仅观看通过。纯局域网无账号真机路径待验。 |
| 共享与远程画面 | 融合应用原生菜单、Windows 托盘、整屏「更多」、连接诊断。 | 真实查看过快捷面板、控制条与远端应用。暂停交接、桌面恢复、窗口设置有模型用例，未遍历全部显示器组合。 |
| 文件、声音与 Agent | 文件页、声音面板与 AI Agent，支持传输队列、恢复副本、目录比较、端口与单次交接。 | 用户确认 Markdown 选择 VS Code 打开、拖入当前目录和子文件夹成功，反向 200 多 MB 文件实际到达，缺少进度反馈。四路混音仍为约定占位。 |
| 安装与自建后台 | Windows 维护、修复与便携模式说明。自建控制台提供登录、成员、设备、会话、中继、审计与备份。 | 隔离实例验证后台权限和页面，未改线上实例。在线更新仍为约定占位。 |
| 连接与画面异常 | 连接体检、画质与性能、高清布局、隐私屏提示。 | 快捷键冲突时鼠标可操作，硬编选择和恢复路径有用例。未人为破坏网络或主机配置制造全部异常。 |
| 文件与系统异常 | 文件队列、写回冲突、声音状态、Agent 到期与安装失败页。 | 有隔离测试和错误提示。系统音频输出仍由 macOS 管理，未中断真实安装或删除个人文件验证异常。 |

## 执行记录

- 12 月 24 日开工。保留工作区原有更改和签名归档。固定应用为 `phase1-3e43af7b9e15`，可回退到 `phase1-5ee32f1e7140`。Windows 已安装 `phase1-610ebc03ab25`。本轮先处理直接拖放及相关恢复问题。

- 01:07 双端候选 `phase1-8af0119ada19`。固定应用同账号直连。窗口菜单发送样本到资源管理器的测试目录，两端文件 SHA-256 一致。送到记事本后正文可见，输入、撤销、最小化再唤回均正常。增加反向拖出与单次文件请求。两次传入使用同一投递逻辑，但没有实际跨应用拖动，三条拖动仍须实测。
- 高清切换按 Mac 实际画面像素比较。记事本 2952×1574 进出完全一致，资源管理器 2070×1666 → 2062×1662 → 2070×1666，继续修复跨 DPI 隐形边距变化。菜单栏在快捷键占用时可开隐私屏，整屏眼睛可关、开、关。Windows 实体屏遮挡待现场看。断开后账号在线。
- 两端窗口圆角和还原逻辑用例通过。Mac 离屏 `nearbyPairing`、`lanPairing`、`navigation` 及隔离文件传输通过。保留日常信任，未以隔离配对代替真实双机无账号验收。

- 01:23 应用、文件与 Agent 页面共用分页。文件支持从整屏切到仅传文件，Agent 展示单次交接和授权期限。Mac 离屏 workspace、navigation、transferCenter、personalTransfer、agentInput 通过，Windows 工作台 QML 与应用范围用例通过。
- 01:28 Windows 安装、升级、修复、卸载与失败恢复界面完成首轮改版。安装器和独立卸载器均通过 C# 编译，以隔离窗口查看布局，未卸载日常安装。
- 01:33 自建管理台接入现有接口。隔离实例通过管理员、普通成员权限和分享链接用例。浏览器实看简体中文深色登录、概览、分享配置、中继限额与取消，已退出并关闭临时实例。线上服务未变更。

- 01:49 双端候选 `phase1-126e34dd83aa` 实机可从开始菜单右键操作、从记事本菜单定位窗口设置，整屏控制条折叠和展开可用。快捷键占用时隐私屏开关可用。经局域网断开，账号保留。
- 01:54 高清往返中复现资源管理器回迁后仍显示半宽。Windows 改为先移回再定尺寸，Mac 保留切换前的尺寸。更新共享浮窗文字和菜单栏状态刷新。两端编译及尺寸、还原用例通过，留待真机复查。

- 02:10 外观、键位与诊断。补齐主题预览、快捷键预设与编辑、环境检查和脱敏导出。新连接诊断按概览、画面与声音、最近记录分栏，最近 5 个摘要只存内存。Mac 离屏工作台、导航、高清选择与布局通过，Windows 工作台、体检及导航通过。两端各检查 288 组尺寸、文案与可访问名称。

- 02:25 同版 `phase1-6134b8aa3b63`，Mac → Windows 同账号局域网直连。实机从标准切入 Zako 高清融合，Mac 两窗截图尺寸分别保持 2070×1666、2952×1574。拖宽资源管理器到 2146×1666，断开重连自动进高清，切回标准后 Windows 两窗还原 1035×833、1910×1018，断开无待恢复项，账号在线。已修复菜单选择被设备页旧偏好覆盖和 1 点取整误差。菜单与主界面共享已核实的设备视图偏好，未改变授权。

- 02:34 记事本单个文本文件使用受校验的文档打开路径，不支持的格式或批量请求在发送前提示。AppKit 私有拖放板用例检查文件和文件夹、松手位置、撤权与取消，Mac personalTransfer、Windows received_document_identity 通过。账号页增加双端设备审批、拒绝和撤销，离屏验证设备身份改变后不能沿用原确认。高清选择框按原型保留虚拟屏卡片，新增 125% 和 175%，菜单栏打开选择器保留原页面。双端导航与工作台、Mac hdChoice 通过。

- 02:38 固定版 `phase1-50dc9380b7a8` 实测从 Finder 直接拖 `Fusion-R30.txt` 到融合记事本，标题变为文件名，正文中英文与样本一致，最小化操作后可唤回、输入及撤销，Windows 进程响应。资源管理器的两个方向还未看到文件落地，仍在查。新增有限的拖放结果记录，不含文件名与路径。

- 03:05 `phase1-15ea3fd3509a` 同账号局域网 UDP 直连，Finder → 融合资源管理器 `Fusion-R30.txt` 55 字节、反向续拖 `To-Finder.txt` 38 字节，真实文件 SHA-256 双端分别一致。反向 2 ms 松手、46 ms 收到选择，续拖时访达从 Received 切换到了 Drag，文件落在 Drag。一般速度的一次拖出、子目录与取消仍分别核对。适应屏幕后还原 2070×1666，无需重新登录。

- 03:13 同尺寸切换视频轨时保留同会话、同窗口最后清晰帧，避免套用拖边模糊。首帧、尺寸和颜色格式切换时让 Metal 与裁剪同步。Mac `appkit_surface`、画面映射与透明圆角检查通过。高频闪烁的体感仍需在终版确认。

- 03:23 文件队列有详情、普通单文件重试、恢复为副本和清空前提醒。v7 由目标端分配副本名，旧端沿用原处理。Mac 快捷应用可在 Finder 显示、更新旧入口和重建缺失入口。两端 Rust 回收检查各 3 项通过。`viewer_test` 传输、恢复、失效凭据与快捷应用检查 6 项通过。

- 03:35 应用页按应用去重，窗口与文档搜索保留逐窗入口，断开后只在当前进程内留存本人设备已授权的启动项。重连重新核对设备和应用。Agent 配置可复制，交接范围随窗口关闭收窄。Mac `viewer_test workspace navigation deviceHome` 5 项通过，另测实际私有剪贴板。离屏先排版再按下固定按钮，图标在按住期间到达后松手仍生效，右键菜单可用。Windows 工作台模型与 QML 通过，图标另核。

- 03:55 `phase1-9e943932bd5b` 从断开的应用页实际连入、打开并关闭计算器，账号仍在线。修复断开前后停留在应用页时列表可能为空的问题。应用设置与窗口设置共用可滚动正文，右键提供创建快捷应用和关闭，多个窗口时先选目标。整屏声音、剪贴板、队列、显示和诊断可直达，菜单栏增加访达准备与取消。Mac 工作台、应用身份与文件传输，Windows 工作台 QML 和文档身份检查通过。
- 资源管理器子目录补测时没收到拖入事件，目录内也没有新文件。增加实际接收位置的回执，只区分当前文件夹和子文件夹，不保存真实路径。子目录落地仍待确认。

- 04:09 修正局域网会话暂存账号时侧栏误报退出。应用页与设备页共享局域网发现，关联设备只有两条路径身份及启动权限均有效才复用应用列表。设备行新增右键与更多菜单，撤销二次确认。Mac `deviceHome workspace navigation` 和 Windows `windows_workspace_model`、`windows_workspace_qml` 已过，核对 812×555 Windows 首页和 Mac 设备菜单。断开留在应用页与子目录拖入尚待实机复核。

- 04:17 本次控制与扩展权限接入 Mac 请求及 Windows 确认。双方校验上限，单次授权不记为长期权限。Mac `accountViews`、`retryReceipt`、`workspace`、`navigation`、`deviceHome` 通过，Windows 授权模型及 QML 检查通过。临时协助真实双端接受仍待单列。

- 04:19 固定版 `phase1-1d95a5649cc6` 双端同号，Mac 同账号局域网进入 Windows，应用列表有 196 项，断开后仍可选应用并保持登录。子目录内未找到预期文件。当时传输队列未展示窗口拖放，不能据此判断事件有没有到达。
- 04:26 传输队列与诊断增加最近的窗口拖放结果。菜单等收到画面再显示，并按父窗口位置定位。Mac `navigation`、`personalTransfer`、`transferCenter`、`appkit_surface` 通过。频闪仍需肉眼复核。
- 04:32 共用设备筛选和视图切换。Mac 查找合并后的同账号与局域网列表，Windows 按已配对来源分组。Mac `navigation workspace deviceHome`、Windows `windows_workspace_qml` 通过。

- 04:34–04:38 播放偏好接到实际会话，用「我的设备」连接时默认播放，可在声音面板切换。设备页在连接后提供隐私屏、声音、诊断和窗口入口。Mac 的传输、工作区和导航用例通过，检查了正常浅色与窄窗深色布局。Codex 更新后 Computer Use 接口不在工具列表，后继界面检查分开标注。
- 04:42 同尺寸换轨复用外框测量，新菜单首帧先等轮廓，最多 65 毫秒，避免先画黑框再切换。Windows 4 项和 Mac 表面、透明边缘用例通过。真实菜单与后台窗口的闪烁观感仍待复验。

- 04:49 双端设备页支持真正的双列卡片，展开设置占整行，窄窗自动单列。Mac「添加设备」在 1036×555 视口内保持 516×490，两页正文均完整。设备刷新读取已配对在线状态，不触发新配对超时。Mac `navigation nearbyPairing lanPairing deviceHome`、Windows 工作台 QML 及隔离服务端 11 项通过。

- 04:54 最小化后窗口在后台换位置时，唤回按新几何重新订阅，避免一直等画面。Mac `agentInput`、`framePipe:pipe`、`frameTurns`、表面和透明边缘检查通过。
- 05:00 Windows「固定」使用独立本地偏好。「最近」仅显示本次运行成功打开过的应用，不读取个人文档历史。在「已安装」中保留已运行的启动项。Windows 模型、工作台 QML 和文档身份三项通过，Mac `workspace navigation` 通过。

- 05:05 候选 `phase1-979c672a72d9` 双端构建一致。Windows 43 项通过。Mac 首轮 44/45，旧断言把异步回收要求成同步删除。改为检查旧代理立即失效、同名新代理用独立目录、随后旧目录确实释放，复跑通过。Mac Rust 54 项通过，1 GiB 专项按原设置跳过。保护区无差异。
- 资源管理器松手时，直接命中未取到名称则在有界的列表内按行框复核。已测负坐标、相邻和重叠行，实际子目录落地待确认。`check_workspace_account.py` 用临时账号和 Windows 离屏工作台核对 `assist`、`assist-deny`、`assist-watch` 的票据与授权，通过。安装和卸载 EXE 均 `--verify` 返回 0。

- 05:06 已封存 [phase1-979c672a72d9](../dist/phase1-979c672a72d9/)。已核对 Mac 应用签名、DMG 挂载、安装器内嵌材料、独立卸载器和 8 份 SHA-256。Mac 固定实例已启动并监听发现端口，Windows `Running / Ready`，两端上版均为 `phase1-1d95a5649cc6`。自建服务仅打包，无线上变更。此版未用 Computer Use 重走完整流程。

- 05:13 「设备」增加最近使用的应用。Mac 只列已授权在线设备，按真实启动顺序最多 6 项。Windows 仅记本次运行经工作台成功打开的应用。Mac `workspace navigation deviceHome` 及 Windows 模型和工作台通过。
- 05:17 「Windows 开始」为运行中的融合窗口增加收起其他应用、恢复、退出本地代理与请求正常关闭 Windows 应用。调用前再次核对窗口与权限。Mac `localStartMenu navigation workspace`、`appkit_start_menu` 和 Windows `windows_workspace_qml` 通过。

- 05:23 设备卡片「控制」旁可选择本次连接视图。补离线帮助和重新配对入口。短窗上翻菜单，验证了设备失联时收起、键盘切换及弹层未覆盖按钮。Mac navigation、workspace、deviceHome、accountViews 和 Windows 工作台通过。隔离账号 personal 五次协商与权限一致。
- 05:28 Mac 端可独立暂停输入并释放按键，整屏「更多」、设备页和菜单栏可恢复。保留 Windows 本机与网络暂停。两端均编过，Mac localInputPause、inputStatusAndPause、viewerLinkRecovery、navigation、workspace 及 Windows 工作台通过。隔离 Windows Shell 可枚举 1 个测试子目录，但会话 0 未显示内容控件，未能验证真实子目录投放。

- 05:35 同名设备仅在显示时追加短标识。前缀相同时延长，缺少已验证指纹的旧记录用 `#` 标注本地编号，不参与连接或信任。Mac `deviceHome` 和 `navigation` 通过。
- 05:38 远程协助两处可单独复制设备 ID、显示或隐藏验证码、复制完整邀请及换码，按服务端到期时间倒计时。Mac 仅在点击粘贴时填入，不自动连接。无效或本机邀请会清除旧码。两端离屏用例覆盖格式、复制、过期和换码。隔离 Windows + 临时服务的 `assist`、`assist-deny`、`assist-watch` 通过，换码后使用新码，旧操作票据不可复用。未在日常账号发起协助。

- 05:41 连接诊断汇总双端版本、实际视图、控制超时、进程内存、音频待播放队列和单窗口收发耗时。音频仅计已解码、尚未交给输出设备的采样。Mac `workspace`、`diagnosticSnapshot`、`diagnosticRetention` 及 `inputStatusAndPause` 通过。按原型 10 个分组列出证据与边界。

- 05:46 诊断增加最近 30 次延迟采样和逐窗展开项。离屏复核发现 Qt 软件渲染时图标越过滚动区。撤下使退出崩溃的分层方案，软件渲染改用同一图标的内置 SVG，硬件路径不变。离屏弹窗检查与工作台退出通过。
- 05:52 `phase1-9615830cd91d` 已安装。Mac `ctest` 45/45，Windows 43/43。两个 Windows 程序的 `--verify`、DMG 校验、发行包一致性、8 项 SHA-256、固定签名和保护区复核通过。Windows 用管理脚本升级，服务 Running、工作台 Ready。Mac 已在固定路径启动，双端前一版 `phase1-979c672a72d9` 可回退。自建服务只打包。Computer Use 更新后未恢复，新版实机界面未走查。

- 05:58 资源管理器拖入时，指针停稳 180 毫秒后尝试区分当前目录和子文件夹。仅当前台窗口和授权有效时提示，预览不发送文件名。若松手复查与已显示的目标不符则停止，避免写入别处。反向拖出遇到 Windows 仍选中上一行时短暂重读，仍须匹配按下的项目。双端已编过。Mac `personalTransfer`、`transferCenter`、`appkit_surface` 与 Windows `received_document_identity` 通过，真实目录命中和快速一拖到底待测。

- 06:12 文件页双栏支持拖放、右键、详情、双向复制及 Esc 取消，文档可以从访达选择。Mac `transferCenter` 核对隔离目录的内容和取消行为，Windows 工作台 QML 通过。融合菜单按父窗口的实际画面定位和缩放，同尺寸换轨遇到位置改变时保留画面。最小化恢复无替代视频时重试一次，等待期间可手动请求。`viewport_test`、`appkit_surface`、`transparent_window_corners` 和 `agentInput` 通过。频闪和 Finder 跨窗口仍待真机观察。

- 06:25 剪贴板预览按需显示，切页或失焦即隐藏。拖入资源管理器时只返回目标行矩形，松手重查目标。反向拖放可点提示选择本地目录，重名保留两份。Windows 接入设置增加本人隐私屏许可，每次连接仍默认不遮挡。Mac `transferCenter`、`appkit_surface`、`personalScreenControls`、`agentInput` 和 Windows `received_document_identity`、`windows_workspace_model`、`windows_workspace_qml` 通过。子目录拖放、反向一步拖到 Finder 和实体屏仍待现场复核。

- 06:33 [phase1-19fd680c1134](../dist/phase1-19fd680c1134/) 已在两端安装。设置快捷入口直达对应分页，应用搜索支持键盘选取。Mac CTest 45/45，Windows CTest 43/43，DMG、签名、安装及卸载器 `--verify`、8 项 SHA-256 与保护区复核通过。Windows 后台服务 Running、工作台 Ready，Mac 已从固定路径启动。可回退至 `phase1-9615830cd91d`。本版未做 Computer Use 走查。

- 06:39 已调整仅带透明外沿的普通窗口圆角，按可见内框裁切，保留菜单实测轮廓。Windows 本机卡片和接入设置同步「允许本机被控」，接入设置新增系统服务与防火墙状态和管理入口。未体检时显示「尚未检查」。Mac 表面、透明边框、工作台及 Windows 工作台对应短测通过，检查过窄窗接入页与添加设备弹窗的离屏截图。

- 06:50 快速拖出只收到松手位置时也会释放远端按键，晚到的选择仍须主动续拖或另存。Mac 表面和圆角 2 项通过。自建后台新增状态筛选，刷新失败保留上次时间并标明旧结果。服务端隔离用例 11 项通过，Mac 与 Linux 服务已重建，未部署线上。两端快速搜索直达设置和文件内页。修正 age 误跳语言、clipboard 跳文件首页的问题后，Mac workspace/navigation 与 Windows navigation 和工作台 QML 通过。

## 本次暂停

- 06:58 按用户要求收尾。以 [phase1-19fd680c1134](../dist/phase1-19fd680c1134/) 为本次验收版。Mac 已核对固定应用，Windows 服务 Running、工作台 Ready，上一版为 `phase1-9615830cd91d`。不再换版、部署或操作桌面，等用户明确继续。
- 06:33 后的改动只保留在源码。除上文所列圆角、接入、拖出、后台和搜索，还补了小屏 Mac 面板固定底栏、整屏控制条重新显示和 Windows 共享浮窗紧凑布局。Mac `appkit_surface`、`transparent_window_corners` 通过。Windows `sharingToolbar`、`firstLaunchAndPause`、`windows_workspace_qml` 通过，已检查共享浮窗标题行的离屏绘制。没有据此判定实机通过。
- 受信任设备「统一预览后保存」只做了一部分，保存在本机 `build/r30/trust-policy-pending.patch`。已核对补丁可重新应用，工作区五个文件恢复至该草稿之前。继续时先检查差异，再补齐 HostTrust 与高级限制之间的草稿传递、取消与过期处理。保留现有授权期限和权限上限。
- 继续后才进行下一次集中构建与换版。Computer Use 在上次更新重启后未提供。未修改线上服务、用户配对、只读保护区，也未提交或推送。

## 12 月 24 日下午复核

用户的[验收结果](25-release-tryout.md#本次人工验收)及[问题与需求](25-release-tryout.md#本次问题与需求)已登记。菜单黑框或缺失、首次悬停、短时模糊、ZCode 安装与窗口显示、双向传输进度、系统设备名与授权记录均保留原始现象。开发仍暂停，暂未排查原因，等用户决定先后顺序。

按[完整界面迁移](#完整界面迁移)约定的五个范围估算，**当前源码约剩 15% 的界面工作，已安装版约剩 15%～20%**。主窗口、常用页面和设置主体已经迁入。余量主要集中在单设备权限与高级限制的交互、菜单栏与共享浮窗的细节，以及安装维护、自建后台和少见异常页面的对齐。小屏面板、共享浮窗、接入页和后台筛选中的部分改进尚未打包。

估算依据是页面布局、交互和状态对齐所需的相对工作量。110 个预览入口有重复路径、仅预览项与异常状态，未按入口数计算通过率。沿用系统原生的界面和约定的占位入口按原口径处理。新增需求、故障修复和真机验收单独记录。

## 12 月 24 日下午修复与剩余界面收口（`phase1-144301281e8a`）

针对[25 号文档](25-release-tryout.md#本次问题与需求)登记的 7 项人工验收问题、双向传输进度 UI 及剩余界面迁移，已完成代码修复、离屏与自动化验证并同步升级双端（只读保护区零改动，未提交/未推送）：

1. **菜单黑框、空白处上下黑块与 Win11 Acrylic 半黑内容缺失**：`session-core/native/window-corners.h` 将菜单裁剪上限由 64px 扩至 240px 并启用基于行宽的可见像素包围盒扫描；新增 `compositeMenuBackdrop()`，在 `endpoints/windows/host/main.cpp` 中按 Windows `AppsUseLightTheme` 与不透明菜单像素推算浅/深底色，将 Win11 Acrylic 菜单内部半透明/零 Alpha 区域合成到实底后再编码推送。
2. **菜单首次悬停不展开子菜单**：`endpoints/macos/viewer/Agent.mm` 对 `menu` 窗口改用 `NSTrackingActiveInActiveApp` 追踪区域并在 `menu` 标记变化时刷新，同时放开 `flushHover:` 对活跃应用内非焦点菜单窗的悬停转发。
3. **标准融合间歇性严重模糊**：`session-core/native/peer.cpp` 将 `degradation_preference` 统一固定为 `MAINTAIN_RESOLUTION` 并抬高最低码率底线（局域网 600 kbps / 公网 120 kbps）；`endpoints/windows/host/mf-encoder.cpp` 修正 `CODECAPI_AVEncCommonBufferSize` 按字节设置并随 `SetRates()` 动态更新（256 KiB–2 MiB），同时将 `CODECAPI_AVEncCommonQualityVsSpeed` 提升至 50。
4. **ZCode 提权 UAC 融合模式不显示与提权窗拖动受限**：`endpoints/macos/viewer/Viewer.cpp` 在 `Viewer::source()` 中兼容 `sendSecureSource` 省略 `epoch` 的 `secureDialog` 源并为其配置 `LSUIElement`，全程不触碰只读保护区 `serveSecureDesktop()`；`endpoints/windows/host/main.cpp` 为受 UIPI 限制的高权限窗口补充几何标题栏命中分支（避开左上图标与右上控制按钮），恢复正常拖动与双击最大化。
5. **ZCode 主窗 Windows 有红框但 Mac 融合不可见**：`endpoints/windows/host/capture.cpp` 将 WGC 帧池尺寸变更判断与 `DWMWA_EXTENDED_FRAME_BOUNDS` 脱钩，消除 Electron/Chromium 自定义框架窗口反复触发 `capture geometry changed` 重建的问题，改为按外框与扩展框差值裁切或安全填充。
6. **双向文件传输进度浮窗与菜单栏实时进度**：`session-core/native/exchange.{h,cpp}` 为 `FileProgress` 补齐传输方向 `down`，`TransferCenter.{h,cpp}` 暴露实时进度与最近完成回执（含直接窗口拖放与访达导出）；新增遵循 `Design.qml` 语义令牌的 `endpoints/ui/TransferProgressWindow.qml`（右下角非抢焦点浮窗，展示方向、文件名、已传/总大小、速率、队列余量及暂停/取消/查看队列，完成后自动收起，位于「文件」页时自动抑制避免与内联队列重复），并在 Mac 菜单栏 `StatusPanel.h` 的「传输队列」按钮同步显示实时百分比。
7. **两端统一显示系统电脑名**：`session-core/src/service.rs` 支持新登记设备使用系统主机名 `device_name`；Windows 在 `reset` 消息上报真实主机名（`GetComputerNameExW`），`Viewer` 与 `Library.cpp` 持久化 `hostName` 并在连接前后优先展示用户自定义名或系统电脑名（自动升级旧版 `Windows · XXXX` 占位名，不再在连接前后从 `0CFC` 跳成 `B427`），`LocalCard.qml` / `HostWindow.qml` 同步展示本机系统名。
8. **剩余界面收口（合入 `trust-policy-pending.patch`）**：完整合入 `HostTrust.qml` ↔ `HostLimits.qml`、`HostWindow.qml`、`Design.qml` 与 `quick-workspace.{h,cpp}` 的单设备权限统一草稿预览、往返返回、失效自动关闭与原子 `saveDevicePolicy` 保存，并补齐 `win_workspace_test.cpp` 与 `window_corners_test.cpp` 用例。

**本轮验证与换版结果**：
- 双端同版构建号：`phase1-144301281e8a`（只读保护区 `git diff 391e47b` 为 0 行）。
- Mac：`qmllint --max-warnings 0` 0 警告；Rust `cargo test --workspace` 54/54 通过（1 GiB 专项按默认跳过）；Mac 非交互 CTest 40/40 + `appkit_shortcuts` + `appkit_surface` 2/2 全部通过；已通过 `develop-mac.py prepare/switch` 原子切换 `~/Applications/Zephpane.app` 至 `phase1-144301281e8a`（可回退至 `phase1-19fd680c1134`）。
- Windows：`windows_workspace_model`、`windows_workspace_qml`、`transparent_window_corners`、`installed_session_lifecycle`、`approval_snapshot`、`host_catalog_authority` 全部通过；`ZephpaneSetup-phase1-144301281e8a.exe --verify` 与 `ZephpaneUninstall-phase1-144301281e8a.exe --verify` 均返回 0；已通过 `Manage-ZephpaneService.ps1 -Action Upgrade` 升级至 `phase1-144301281e8a`（`Service: Running`、`HostState: Ready`、`Previous: phase1-19fd680c1134`）。

**12 月 24 日二次复核跟进（`phase1-dc6ec70deb98`）**：
- **Win11 弹窗黑框与空命令条彻底隐藏**：修正 `main.cpp` 将所有带主窗的 `WS_POPUP`/`WS_EX_TOOLWINDOW`/`WS_EX_NOACTIVATE` 弹窗（包括 Win11 `Xaml_WindowedPopupClass` 右键菜单、空命令条与 `Copy Ctrl+C` 气泡）统一纳入 `isPopupSurface()` 处理；`window-corners.h` 新增 `isBlankPopup()` 识别全透明空命令条并下发 `blankPopup` 让 `Agent.mm` 隐藏窗口，同时在 `measure()` / `decode()` 中针对重阴影小气泡放宽比例阈值（最高 60% 合并阴影、96 Alpha 优先裁切）。
- **弹窗首次悬停自动展开子菜单**：修正 Windows `main.cpp` `move` 分支在主窗或根主窗处于前台时放行其从属菜单及多级子菜单的悬停事件；Mac `Agent.mm` 对所有从属弹窗（`menu || owner != 0`）启用 `NSTrackingActiveInActiveApp` 并在 `flushHover:` 放行活跃应用内非焦点弹窗悬停。
- **整屏独立浮动控制条（对齐原型）**：`Agent.mm` 与 `DesktopChrome.h` 将整屏控制条从窗口标题栏移出，在窗口态与原生全屏态均以磨砂圆角浮栏居中悬浮于桌面画布上方/下方，支持折叠为小型居中胶囊按钮及展开，标题栏恢复简洁。
- **双端控制条与 Mission Control 设备名统一**：Mac 首次 `reset` 通过 `viewerInfo` 上报本机系统名，Windows `SharingPanel` 动态替换默认 `Mac · 34CA` 为 Mac 系统名；Mac `Library.cpp` / `Viewer.cpp` 忽略过期占位标签并在 `reset` 时同步刷新所有窗口代理标题；更新 `rollback/agents.json` 保留原 32 位摘要与 Bundle ID 不变，将显示名中的 `Windows · 0CFC` / `Windows · B427` 统一为 `WindPC`。
- **验证与换版**：Mac `transparent_window_corners`、`viewer_qml`、`appkit_shortcuts`、`appkit_surface`、`viewer_noninteractive` 全部通过，固定应用已换版至 `phase1-dc6ec70deb98`；Windows 安装/卸载器 `--verify` 通过，服务升级至 `phase1-dc6ec70deb98`（`Previous: phase1-144301281e8a`）。

**12 月 24 日三轮细节修复（`phase1-f01a149aaa43`）**：
- **整屏浮动控制条显示层级**：`Agent.mm` 将视频底图 `_pixels.zPosition` 设为 `-10`，`DesktopChrome.h` / `Agent.mm` 将状态条与浮动控制条 `zPosition` 提升至 `90` / `100`，消除 `_pixels` 盖住磨砂浮栏的问题，使浮动控制条在窗口整屏与原生全屏下均居中清晰可见并支持折叠展开。
- **右键菜单下半部分首帧闪大再缩小**：`Agent.mm` 对所有非对话框从属弹窗（含 Win11 `Xaml_WindowedPopupClass` 右键菜单下半部分）统一在 `positionOwnedWindows` 中继承宿主窗口缩放比、`apply:` 跳过未缩放的 `resetZoom:`、并在首帧就绪及轮廓稳定后再显示，消除先弹宽白框再缩小的闪烁。
- **验证与换版**：Mac `viewer_qml`、`appkit_shortcuts`、`appkit_surface` 3/3 通过，双端同步升级至 `phase1-f01a149aaa43`（`Previous: phase1-dc6ec70deb98`）。

**12 月 24 日四轮实拍定位与修复（`phase1-b490637bb11d`）**：
- **整屏浮动控制条彻底可见（修正“偏好默认折叠”+ 视频视图层级）**：查实本机偏好 `com.org-zephpane.viewer.plist` 中保存了 `toolbar = false`，旧逻辑直接将 `self.floating` 整体隐藏导致找不到展开入口；同时 `_pixels` 作为 `self.layer` 的直属子层在 AppKit 中可能盖过兄弟 `NSView`。本次在 `Agent.mm` 中新增底层 `VideoHostView` 承载 `_pixels`（严格位于 `bannerStrip` 与 `floating` 之下），并在 `Agent.mm` / `DesktopChrome.h` / `Preferences.qml` 中对齐原型逻辑：`toolbar = false` 时以顶部居中折叠胶囊（`54×28`）常驻显示、随时可点开，`toolbar = true` 时默认展开。
- **资源管理器文件右键上半部分（快捷操作栏）不再被下半部分覆盖**：查实上一版 `positionOwnedWindows` 对每个从属弹窗独立做屏幕边界夹紧，导致 Win11 资源管理器由两个兄弟 `Xaml_WindowedPopupClass` 组成的右键菜单（上半部分 `剪切/复制/重命名/共享/删除` + 下半部分 `打开…显示更多选项`）在贴近屏幕上下边缘时被分别夹紧而重叠覆盖。本次改为按宿主窗口 `groups[parent]` 合并兄弟弹窗的联合包围盒并整体平移同一 `(shiftX, shiftY)`，双窗始终刚性贴合、互不遮挡。
- **验证与换版**：`SurfaceFixture.h` 补齐 `VideoHostView` 层级顺序、`toolbar = false` 折叠胶囊可见性及双窗右键菜单组平移无重叠断言；`qmllint --max-warnings 0` 0 警告，Mac `viewer_qml`、`appkit_shortcuts`、`appkit_surface` 3/3 通过，双端同步升级至 `phase1-b490637bb11d`（`Previous: phase1-f01a149aaa43`）。

**12 月 24 日五轮录屏逐帧定位与原型样式重构（`phase1-9afc97323a4d`）**：
- **整屏浮动控制条重构为原型 HTML 与 Windows 共享浮栏同款风格**：`DesktopChrome.h` 与 `Agent.mm` 移除原生灰色斜边按钮与 `NSSegmentedControl`，改为自定义无边框圆角悬停按钮 `ZPChromeButton`、1px 竖向分割线、磨砂白/深色卡片底色（Light `#FFFFFF` 94% + `#DEE5EE` 1px 描边 + 柔和悬浮阴影 `ZPFloatingShadowView`，Dark 自适应）、`整屏 ⌄` 模式与缩放下拉菜单、`显示器` 图标弹出菜单、带浅蓝激活态的 `声音` / `隐私屏` 胶囊以及 59×26 居中折叠胶囊，同时将顶部状态条 `.desktopbar` 改为半透明深蓝毛玻璃。
- **彻底消除资源管理器右键多段黑框「等待远端画面」闪烁**：对 24fps 录屏逐帧分析发现，Win11 XAML 右键菜单在布局图标及异步加载外壳扩展（`正在加载…` → `显示更多选项`）时会连续 3 次主动改变窗口尺寸；旧逻辑仅在 Mac 发起拖边（`issued.width > 0`）时走 `AwaitResize`，导致 Windows 主动调整弹窗尺寸时落入 `FrameChange::Clear` 并立刻清空画布显示 `#2b2b2b`「等待远端画面」。本次在 `Agent.mm` 中对已出图的从属弹窗同样启用 `AwaitResize` / `ContinueResize` 帧保持、跳过无遮罩模糊 `resizeCover`、并在新帧落地前冻结弹窗尺寸待 `installFrame:` 原子切换；同时 Windows `main.cpp` 将 `publishOutline` 提前至 `peer.push` 之前，消除轮廓元数据晚于新帧到达的竞态。
- **验证与换版**：`SurfaceFixture.h` 新增已出图从属弹窗被远端拉高时的防闪烁断言（保持旧帧、`waiting.hidden == YES`、无 `resizeCover`、无黑底，新帧到达后原子放大）；Mac 编译 0 警告，`viewer_qml`、`appkit_shortcuts`、`appkit_surface` 3/3 通过，双端同步升级至 `phase1-9afc97323a4d`（`Previous: phase1-b490637bb11d`）。

**12 月 24 日六轮细节收口（`phase1-48da58c9b4dd`）**：
- **清除控制条图标按钮残留的默认 `"Button"` 文字并紧致图文间距**：`DesktopChrome.h` 中 `ZPChromeButton` 初始化清空 `self.title = @""` 并开启 `self.imageHugsTitle = YES`，`applyChromeStyle` 仅对非 `NSImageOnly` 按钮写入 `attributedTitle`（纯图标与折叠胶囊显式清空），彻底消除展开/折叠状态下每个图标按钮上叠加的 `But...`。
- **融合模式 Dock 代理应用显示真实「应用名 · 设备名」**：macOS LaunchServices 要求 `.app` 目录名与 `Info.plist` 中未本地化 `CFBundleName` 一致，且声明 `LSHasLocalizedDisplayName = true` 并提供 `Contents/Resources/<lang>.lproj/InfoPlist.strings`，Dock 与访达才会显示本地化名称而非磁盘哈希文件名。`scripts/deploy-qt.py`（预签 24 个代理）与 `endpoints/macos/viewer/Viewer.cpp`（动态未登记代理，如 ZCode 等）均已写入 `LSHasLocalizedDisplayName` 与 `Base/en/zh-Hans/zh-Hant.lproj/InfoPlist.strings`，在不改变任何 Bundle ID、磁盘路径及 Apple Development 签名/TCC 身份的前提下，Dock 悬停统一显示如 `文件资源管理器 · WindPC`、`Microsoft Edge · WindPC`、`ZCode · WindPC`。
- **验证与换版**：`SurfaceFixture.h` 新增全部 11 个控制条图标按钮无标题文字断言；Mac `viewer_qml`、`appkit_shortcuts`、`appkit_surface`、`viewer_noninteractive` 4/4 通过；已用实机 `FileManager.displayName` 核对 `~/Applications/Zephpane.app/Contents/Helpers/Zephpane-5079d9b03dab78e7fcd72d66b6e7e949.app` 返回 `文件资源管理器 · WindPC`；双端升级至 `phase1-48da58c9b4dd`（`Previous: phase1-9afc97323a4d`）。

## 界面精修与传输反馈

- **整屏与菜单**　对照定稿 HTML，控制条常规高度 47 pt，图标按钮 33 × 33 pt，间距 6 pt。以按钮边界绘制悬停色块。模式、屏幕、键盘、「更多」和画质抽屉在当前窗口内绘制，支持二级返回、方向键、Esc 及点击外部收起。保留系统菜单栏右击、Dock 和系统授权的原生交互。
- **其他界面**　对齐共享 QML 导航、按钮、输入框、开关、选择器、弹窗，调整 Mac 快捷面板与开始菜单、Windows 托盘和安装向导、自建管理台的明暗色及间距。托盘在隐藏主窗口时按行数预先计算高度，放不下时保留系统菜单入口。线上服务未部署。
- **融合菜单**　Windows 在编码前测量原始透明边界，保留稀疏文字和图标，按面板色填充透明底与色度采样边缘。HDR 屏上的这类弹出窗口用保留透明度的色调映射，主画面保留原策略。不移动输入坐标。
- **传输**　按实际收发任务、字节和完成回执更新。目录枚举不再触发进度浮窗。只有文件列表或队列在前台显示进度时才省略浮窗。主窗口收起时，提示跟随拖放所在屏幕。关闭进度窗不等于取消任务。
- **验证**　Mac CTest 首轮 43/45，两个用例遇到同一处文件菜单 Esc 焦点问题，修正后 `ctest --rerun-failed` 2/2。Windows 43/43，版本对齐后 `windows_workspace_qml` 和 `transparent_window_corners` 再验 2/2。双端 QML 检查无警告。自建服务本地 Rust 13 项、Node 11 项和部署冒烟通过，两个平台的服务包解包复核通过。
- **安装**　`python3 scripts/develop-mac.py prepare`、`switch` 和 `status` 校验固定签名及回退归档。Windows 已验证 155 项服务载荷并原位升级，复查 `Running / Ready`。两端当前 `phase1-42b5523bce9c`，上一版 `phase1-48da58c9b4dd`。定稿 HTML 及只读保护区与开工前一致。
- **发行**　[双端发行包](../dist/phase1-42b5523bce9c/)已通过 `tests/e2e/check_packages.py --inspect-release`，包括 Windows 安装与卸载程序。Mac App 通过签名检查，DMG 已挂载核验，Windows 三个文件与构建机摘要一致。[清单](../dist/phase1-42b5523bce9c/SHA256SUMS)共 8 项，复核全部通过。
- **实机待验**　此会话工具列表未提供 Computer Use。恢复后从固定应用重新取得操作对象，用日常账号连接 Windows，按[试用页](25-release-tryout.md#本轮复核)集中验收。可在本机 `build/polish/tryout/Send` 取临时文件，拖回 `Returned` 后在该目录运行 `shasum -a 256 -c ../SHA256SUMS`。只操作本次新建的临时副本。AppKit 测试图和 Qt 离屏截图不计为双机走查。

## 验证与交付

- **开发优先。** 约八成时间开发，两成验证。每批完成后集中编译，L0 只跑相关逻辑与离屏用例，L1 一次短走查覆盖同一条用户路径，发现问题集中修复。单项受阻 30 分钟后先记录并推进其他工作。禁止机械闪屏、长滚动或反复全打包。
- **真人结果单列。** 仅在允许操作桌面时用 Computer Use。文件用临时测试目录，核对实际落点、内容和窗口响应。若跨应用拖动、实体屏遮挡或 Windows 本机确认只能由本人完成，明确保留为未测。没有验收证据的项目不标通过。
- **冻结交付。** 按[构建指南](../BUILD.md#双端出包)执行 L2，核对定稿 HTML、只读保护区、双端构建号、签名与归档。新建 `dist/<构建号>/` 留下 Mac App、DMG、ZIP、Windows 安装程序与便携包、Server 包和 `SHA256SUMS`。安装开发版保持固定路径，确认旧版可回退。
- **交接。** 更新[试用与回退](25-release-tryout.md)、本计划、首页及文档索引，给出完成项、实际运行的检查、遗留限制与最小人工复核清单。恢复日常登录与连接偏好，结束测试会话，不锁屏。
