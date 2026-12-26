# 32 · Mac 控制 Windows 人工验收交接

2026-12-26 · v1.5 · 双端稳定版 `phase1-2a2c734aa810`（回退基线 `phase1-bf80422f371f`，本机紧邻上一版 `phase1-d62f00ce6e23`）。

## 2026-12-26 修复验收完成（`phase1-2a2c734aa810`）

用户现场实测确认第 **1～4 项**、临时整屏开始菜单防黑框以及 Windows 共享浮窗重排残影修复**全部通过**；双端正式发行包 [phase1-2a2c734aa810](../dist/phase1-2a2c734aa810/) 已通过 8 项摘要、`check_packages.py --inspect-release` 与 Windows 安装/卸载自检，双端旧产物已按[稳定版保留规则](10-computer-use.md#稳定版保留规则)动态更新清理（保留当前稳定版 `phase1-2a2c734aa810`、紧邻回退版 `phase1-d62f00ce6e23` 与完整发行回退基线 `phase1-bf80422f371f`）。第 5 项（Word 首次 `Ctrl+D`）保留轻量诊断供后续跟进。

- **修复 Windows 共享浮窗动态重排截断与残影**（[sharing.h](../endpoints/windows/host/sharing.h) & [sharing-style.h](../endpoints/windows/host/sharing-style.h)）：在 `SharingPanel::arrange()` 中改为先计算最终高度并调整父窗口大小（加 `SWP_NOCOPYBITS`）及圆角区域，再一次性重排子控件，最后以 `RedrawWindow(..., RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW)` 完整擦除旧背景并重绘子按钮；窗口类补齐 `CS_HREDRAW | CS_VREDRAW` 并在创建后按 `GetDpiForWindow` 同步 DPI。未改动 `elevatedInputHook`、`lockBoundary` 与任何界面样式。

以下为同日已通过实测的前两步修复（`phase1-d62f00ce6e23` / `phase1-13c865f184f3`）：

- **过滤 Windows 11 开始菜单/搜索及系统壳浮窗**（[catalog.cpp](../endpoints/windows/host/catalog.cpp)）：在 `shellChrome()` 补全 `searchhost.exe`、`searchapp.exe`、`searchui.exe`、`widgets.exe`、`widgetservice.exe`、`tabtip.exe`、`lockapp.exe`、`screenclippinghost.exe`、`peopleexperiencehost.exe`、`cortana.exe` 以及 Win11 壳窗口类（`xamlexplorerhostislandwindow`、`toplevelwindowforoverflowxamlisland`、`multitaskingviewframe`、`shell_inputswitchtoplevelwindow`、`tasklistthumbnailwnd`、`foregroundstaging` 与 `explorer.exe` 托管的 XAML/CoreWindow 壳窗）；新增 `owner` 为壳窗口（如任务栏/开始/搜索宿主）时的弹窗过滤以及空 `ApplicationFrameWindow` 拦截，避免在融合模式或临时整屏下被捕获为黑框，同时保留「打开方式」、文件选择器与资源管理器菜单正常捕获。

以下记录上一步在 `phase1-13c865f184f3` 完成并已通过用户现场复验的第 1～4 项修复：

1. **阻止 Windows 反向拖出误投后方窗口**：Mac 端 [Agent.mm](../endpoints/macos/viewer/Agent.mm) 在融合资源管理器出界拖动与松手时（含 `problem == "selection"`）一律拦截窗外普通 `move`/`up` 并走 `blur` (`finderDrag`) 安全取消；Windows 端 [main.cpp](../endpoints/windows/host/main.cpp) 放宽 `finderOutside` 与 `blur` 取消判定（先发 `VK_ESCAPE` 再释放左键）并禁止融合资源管理器左键拖动投影到后方其他窗口；[file-drop.cpp](../endpoints/windows/host/file-drop.cpp) 放宽 `selection()` 选区同步并绑定点击点所在标签。
2. **修复 Finder 拖入多标签资源管理器误投第 1 标签**：[file-drop.h](../endpoints/windows/host/file-drop.h) / [file-drop.cpp](../endpoints/windows/host/file-drop.cpp) 重写 `activeFolder()`，改为结合松手点祖先链（`pane`/`ShellTabWindowClass`）与 Z-order 最顶层可见 `ShellTabWindowClass` 交叉匹配，冲突或歧义时中止而不盲选第 0 项；`Target::sameFolder()` 同时校验 `pane` 句柄。
3. **修复 Word、Excel、Windows Terminal 标题栏及 Terminal 标签按钮**：[mouse-input.h](../endpoints/windows/host/mouse-input.h) 修正 `CaptionResult::effective()` 不再将 `NetUIHWND` 返回的 `HTCLOSE`/`HTMINBUTTON`/`HTMAXBUTTON` 落回 `HTCAPTION`；新增限时 MTA UIA 标题栏控件分辨（[file-drop.cpp](../endpoints/windows/host/file-drop.cpp) `refineCaption` + [mouse-input.h](../endpoints/windows/host/mouse-input.h) `classifyCaptionControl`），在 `HTCAPTION` 命中时将最小化/最大化-还原按钮精准归为 `HTMINBUTTON`/`HTMAXBUTTON`，将关闭、Terminal 新建/关闭标签、标签页、搜索框等交互控件透传为 `HTCLIENT`，空白标题区保持 Mac 本地拖动。
4. **修复整屏两处「Windows 开始」无响应**：Windows [main.cpp](../endpoints/windows/host/main.cpp) 新增整屏白名单原子热键 `desktopShortcut`（`start`/`switch`/`tasks`，不依赖已聚焦普通窗口，单屏自动确保光标在当前观看屏上，完整保留仅观看/暂停/交接选定限制）；Mac [Viewer.cpp](../endpoints/macos/viewer/Viewer.cpp)、[Agent.mm](../endpoints/macos/viewer/Agent.mm)、[DesktopChrome.h](../endpoints/macos/viewer/DesktopChrome.h) 与 [DesktopCommands.h](../endpoints/macos/viewer/DesktopCommands.h) 统一工具栏与自绘弹窗焦点恢复及校验。
5. **测试验证**：Windows `host_test.exe` 通过（含多标签筛选、`CaptionResult`、UIA 控件分类）；Mac `viewer_qml`、`appkit_shortcuts`、`appkit_surface`、`viewer_noninteractive` 4/4 通过（含窗外 `selection` 拦截与整屏两处开始入口）；固定签名代理 32/32 匹配，安全桌面/服务保护区零改动。

---

以下保留 2026-12-25 原始人工验收交接基线（`phase1-bf80422f371f` / 提交 `e0521a5`）：

本次只读核对代码、版本和文件元数据，未复现、修复或回归。下列现象来自用户实测，代码分支可确认，触发原因仍待取证。与 [31 的历史记录](31-daily-use.md) 有差异时，以本次人工验收为准。

| 验收组 | 结论 |
| --- | --- |
| 1、2、3、7 | 融合菜单与清晰度、高清融合与窗口还原、ZCode 与系统弹窗、连接与恢复均通过。 |
| 4 | 双向跨应用拖放未通过。Mac 拖入会写错标签目录，Windows 拖出可能误投后方窗口。文件页传输、菜单发送及过往的回执单测不能代替真实拖放。 |
| 5 | 原 Office 输入用例通过。新增标题栏和标签按钮失效，另有 Word 首次快捷键问题。 |
| 6 | 融合切整屏流畅、无黑屏，隐私屏正常。两个「Windows 开始」入口无响应。 |

## 1. 优先阻止 Windows 文件误投给后方窗口

**现场**　融合资源管理器叠在记事本上。拖文件出窗口到 Mac 桌面，指针受边界限制，松手后 Mac 没有文件，Windows 记事本却打开了它。

**线索较强**　[Agent.mm 的拖动与松手](../endpoints/macos/viewer/Agent.mm#L3302) 在 `finderOffer.problem == "selection"` 时跳过越界拦截，松手分支也没有包含该状态，可能继续发普通 `move/up`。[Windows 选取文件](../endpoints/windows/host/main.cpp#L1269) 无有效项时会返回 `selection`。[越界处理](../endpoints/windows/host/main.cpp#L3007) 依赖匹配的手势和 `finderOutside`，普通拖动时又允许鼠标落在别的窗口。尚未证实当时收到了哪种回复。

**下一步**　按一次手势核对 `finderDrag` 是否启用、按下命中的文件行、选取结果、越界标记和最终释放位置。优先修正已识别文件拖动出界后选取失败、迟到、无回复及直接在界外松手的处理。核对 [Windows 取消分支](../endpoints/windows/host/main.cpp#L2796)，确保只取消对应资源管理器的拖动，再释放按键。失败给出明确提示，不把松手送给后方应用，不吞掉窗口内正常拖动和框选。

**通过条件**　资源管理器后放空白记事本，用临时文本文件拖到 Mac 桌面，一次落地且内容一致。选取失败或取消时两端均无误投、无卡键，记事本内容始终不变。

## 2. Finder 拖入资源管理器时误投到第一个标签（用户已确认落点）

**现场补充**　Windows 11 的同一资源管理器窗口开了三个标签。第一标签是 `IDA`，用户正在第三标签「下载」里松手。进度窗出现后「下载」里没有文件，第二次拖入提示重名。用户随后在第一标签的 `IDA` 文件夹找到了文件。此次传输已落盘，目录选错。重名提示与重复命中第一标签相符，第二次写入结果未核实。请勿移动或覆盖用户原件。

**优先排查**　[activeFolder()](../endpoints/windows/host/file-drop.cpp#L51) 按 `IShellWindows` 的枚举顺序处理各项，对各自的 `IShellBrowser` 调用 `QueryActiveShellView`，通过 `IsWindowVisible(pane)`、同一顶层窗口和目录有效性检查后就返回第一个候选。这个函数没有接收松手坐标，也没有独立核实该窗格属于当前选中的标签。若多个标签同时满足条件，枚举顺序可能决定实际目录。此分支需抓一次多标签现场确认，不能直接改成取最后一个。

**为何复查仍可能放行**　[resolve()](../endpoints/windows/host/file-drop.cpp#L462) 先选目录，再判断是否命中子文件夹。结尾调用同一函数复核。[预览与提交](../endpoints/windows/host/main.cpp#L735) 即使两次得到相同结果，也可能一直选错。文件可正常提交、触发冲突提示。首查目标选择，不要通过刷新、重传或修改重名策略掩盖误投。

**建议处理**　按同一拖动手势，在 Windows 本地短暂对照每个候选窗格、实际命中的子窗口祖先链、当前选中标签、目标目录标识与提交回执。优先以松手点所在的真实文件列表匹配视图，再用选中标签核实。空白区、离屏点或无法唯一确定目标时，拿不到可靠归属就中止并提示。预览到松手若已换标签，作废旧目标。确认后绑定已选目录，传输中再切换标签也不能改投。保留子目录判断、授权与路径隐私边界。

**通过条件**　用三个不同临时目录模拟该布局。分别激活第 3、2、1 个标签，拖到空白区和子文件夹。仅目标目录出现预期文件，其他目录零新增。再验证重排标签、预览后切标签及同名副本，避免按固定序号选择。反向拖出也会在 [selection()](../endpoints/windows/host/file-drop.cpp#L388) 复用同一函数，需补测从第三个标签拖回 Finder。后方记事本误收仍按第 1 项独立检查。

## 3. 融合标题栏与 Windows Terminal 标签按钮

**现场**　Word、Excel、Windows Terminal 的最小化、最大化和关闭均无效。Terminal 的标签关闭和新建也无效。

**分支**　[Mac 边缘判断](../endpoints/macos/viewer/Agent.mm#L2935) 会截取最外侧 5 点做缩放。[Windows 命中判断](../endpoints/windows/host/mouse-input.h#L69) 对 Office 的特定 NetUI 子窗口有特殊处理。[主机分发](../endpoints/windows/host/main.cpp#L3053) 把 `HTCAPTION / HTMINBUTTON / HTMAXBUTTON` 转成 Mac 移动、最小化或适配窗口，[Mac 接收](../endpoints/macos/viewer/Agent.mm#L3000) 还会校验手势和窗口几何。真正的 `HTCLOSE` 没走这条本地分支。不能把所有按钮失效都归因于最小化回调。

**下一步**　各取一次按钮中心点击，对照现有 `event → dispatch → hit-test`、根窗与子窗返回值、`local-*` 或拒绝原因。未发出先查边缘拦截，误判为拖动则收窄标题命中，正确回包未执行则查手势和几何版本。客户区按钮须保持完整按下与松开。用空文档、空终端验证全部按钮一次生效，空白标题栏仍可拖，边缘仍可缩放。

## 4. 整屏两处「Windows 开始」均无响应

[工具栏](../endpoints/macos/viewer/DesktopChrome.h#L195) 和 [更多菜单](../endpoints/macos/viewer/DesktopCommands.h#L223) 都调用 [desktopKey:](../endpoints/macos/viewer/Agent.mm#L3733) 发送 `Ctrl+Esc`。按钮可用条件比执行条件宽，实际发送还检查焦点、第一响应者、在按键及输入法合成状态。[Windows 键盘入口](../endpoints/windows/host/main.cpp#L3389) 还会核对输入来源和焦点。

先比较刚切整屏、点过远端桌面后两种情况。核对四个按键事件是否发齐、Windows 有无 `key-focus` 拒绝、开始菜单是否在另一块屏上打开。若为焦点问题，统一两入口在菜单关闭后恢复当前整屏输入焦点再发送，不能执行时显示原因。保留仅观看和暂停限制。两入口应各一次打开，Esc 关闭，无残留 Ctrl。

## 5. 较低优先级 · Word 首次 Ctrl+D

启动页按 Esc 进入空白文档，直接按 Ctrl+D 无效，点一下文档后有效。[此前已复现](31-daily-use.md#L146)，[额外激活窗口无效](31-daily-use.md#L155)。优先比较文档子控件焦点与首个按键到达时机，区分 Word 本机行为和融合焦点切换。不要自动点击或重放按键。验收时只按一次 Ctrl+D，应只弹一个字体框。

## 接手边界

按上面顺序修复，先完成 [31 的前三部分](31-daily-use.md#顺序与通过条件) 再开后续功能。按 [固定应用流程](10-computer-use.md) 从 `~/Applications/Zephpane.app` 联测。保留签名、回退包、SSH、PATH、UAC 策略与既有只读保护区，勿改 Windows 服务、系统桥接和安全桌面相关逻辑。只做针对性短验证，记录两端版本、视图模式、实际连接路径及观察结果。
