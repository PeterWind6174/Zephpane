# 单窗 UI Automation

本模块只接收主机目录中已经获准的一个顶层窗口。轻量窗口目录、设备与应用限制、Agent 授权、人工接管和发送结果前的复核由主机负责。Windows 的手工输入权限不能单独启用本模块。

执行端要求目标与主机属于同一登录会话、同一用户 SID，且仍位于可交互的默认桌面。目标完整性等级不能高于主机，提权窗口一律拒绝。身份或桌面状态无法核实也会拒绝。

## 接入

在主机完成每显示器 DPI 感知与 WinRT MTA 初始化后，先分派工作进程，再初始化 WebRTC、单实例互斥体、控制台日志和共享界面。

```cpp
#include "uia/uia.h"

if (argc == 2 && !wcscmp(argv[1], L"--uia-worker"))
  return zeph::uia::worker();
```

主机在授权通过、窗口仍在目录、应用未被禁止且请求序号有效后构造本地参数。实例、几何与代际均为非零值。操作需要查询和输入两项授权。主机还须检查人工优先级、接管代际和后台权限。不要把对端发送的布尔值、PID、HWND、路径、命令行或进程参数传入本地权限记录。

```cpp
auto &s = live.source;
winrt::handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
zeph::uia::Access access{query, input, epoch, live.id, live.geometry,
                         s.rect, s.dpi};
auto pending = zeph::uia::submit(s.window, s.pid, queryObject, access,
                                 cancel.get());

// In later turns of the host MTA loop
if (pending.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
  auto response = pending.get();
  // Recheck epoch, operation, scope, source, geometry and cancellation before delivery.
}
```

每个请求保留自己的手动复位事件。窗口销毁或替换、应用限制改变、切换会话、锁屏、撤权和断开时立即 `SetEvent(cancel.get())` 并丢弃结果。人工接管也要取消尚未完成的写操作。事件置位后不再重置。每个主机进程同时至多一项任务，冲突返回 `busy`，没有等待队列。主机只轮询 future，避免在采集循环等待。MTA 初始化等不可恢复的运行时错误可能令 `get()` 抛出异常，应在主机边界按失败处理。

工作进程只运行当前程序的固定分支。父进程建立两个匿名管道，用继承名单传递管道端和同步事件，使用进程创建属性把子进程直接放进限额作业。作业限制一个进程和 256 MiB 提交内存，父进程关闭作业时释放子进程。私有帧包含主机核准的窗口和进程身份、授权代际及子进程所需的签名材料。对端只接收结果 JSON。子进程会验证管道对端的进程和程序路径，不从控制台、网络或文件接收目标。作业限制用于故障隔离，工作进程仍使用本机登录用户的权限。

## 单次请求

| action | 请求字段 | 成功结果 |
| --- | --- | --- |
| `tree` | `depth` 默认 8，`limit` 默认 96，均可省略 | `nodes` 按前序排列，根节点深度 0，`parent` 为空字符串 |
| `find` | `name` 子串、`role` 和 `automationId` 精确匹配，`focused` 接受布尔值。至少一项，区分大小写，条件取交集。也接受 `depth` 和 `limit` | `nodes` 只含匹配项，父元素可能未入选 |
| `state` | `element` | `node` 及支持的状态字段 |
| `caret` | 可选 `element`，省略时仅查本窗内有键盘焦点的编辑框或文档 | `caret` 含 `x,y,width,height`。优先使用活动的 TextPattern2 插入点，旧式 Edit 可回退到同一控件的系统插入点 |
| `invoke`、`toggle`、`select`、`expand`、`collapse`、`focus` | `element` | `dispatched:true` 表示一次语义调用返回成功，实际 UI 变化须复查 |
| `setValue` | `element` 和 `text`。仅限已聚焦、可写、非密码且支持 ValuePattern 的 Edit。替换整个值，空字符串会清空 | `dispatched:true`。不调用键盘、剪贴板和坐标输入 |
| `protection` | 无 | `protection`、`truncated`、`affinityKnown`、`captureSafe:false`。不读取名称或文本 |

查找按钮可使用 `{"action":"find","role":"Button","name":"Synthetic Invoke","limit":4}`。查询已经选中窗口内有键盘焦点的控件时使用以下请求。

```json
{"action":"find","focused":true}
```

此查询仅筛选同一可见树中的焦点标记，不会激活窗口或移动焦点。可以再加 `role` 限制类型。使用 Mac 的 `zephpane_controls` 时还需带上刚从 `zephpane_windows` 取得的 `epoch`、`id` 和 `geometry`。返回的是查询时的状态，执行写入仍会独立检查焦点、权限和目标。

`nodes` 中的记录含 `element,parent,depth,role,name,automationId,x,y,width,height,enabled,focused,actions`。坐标为相对目录中 DWM 窗口边框左上角的物理像素，矩形裁切到该边框。只读调用的 `actions` 为空。具备写权限时列出可用模式，实际执行仍须通过焦点、可见性和目标复核。按可用能力返回 `readOnly`、`toggleState`、`selected`、`expandState`。状态数值使用 Windows UIA 枚举。仅显式 `state` 对安全 Edit 请求 ValuePattern 的值，`value` 最多 4096 个 UTF-16 单元，`valueTruncated` 标注截断。展示时将 C0 控制字符和 DEL 替换为空格。

元素标识为 64 个小写十六进制字符，约 60 秒后失效。标识使用本机进程的随机密钥进行 HMAC 校验，绑定本次授权、窗口实例、几何、进程创建时间、父级、控件运行时标识、类型、名称、自动化 ID 和位置。变更后重新查找。不得以相同文本、列表位置或坐标自动重试。主机仍须按操作序号拒绝重放，在目录判定 HWND 复用时分配新实例。

请求最多 16 KiB UTF-8，响应最多 144 KiB。深度范围 0～24，节点上限 1～256。最多检查 512 个原始节点。名称和筛选值最多 256 个 UTF-16 单元。名称过长时给出 `labelTruncated:true`，相应控件不可写。输入最多 4096 个 UTF-16 单元，拒绝控制字符及无效代理对。只接受表中字段。当 `tree` 或 `find` 仅返回部分结果时，`truncated:true` 和 `truncatedBy` 会指出一项限制。`limit` 指本次结果条数，`depth` 指最大层数，`visited` 指遍历节点预算，`bytes` 指响应大小，`time` 指时间预算，`provider` 表示部分控件不可读。优先报告导致遍历停止的限制。遇到条数或字节限制可以改用较具体的 `find`。部分结果中没有某项时，不能据此断言控件不存在。密码、其他进程、越过根窗口的控件和不可见控件不返回正文。UIA 不可靠、自绘或跨进程宿主可能仅返回部分树。

## 保护和失败

`protection` 只提供否决信号。发现密码控件返回 `password`，发现非零窗口显示保护返回 `protected`。原始树非空、有可见子控件、限定遍历完整且没有发现上述风险时返回 `clear`，其他情况返回 `unknown` 或失败。[GetWindowDisplayAffinity 的适用条件](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowdisplayaffinity)限制了它的覆盖范围，查询不到时 `affinityKnown` 为假。自绘像素、提供方遗漏和检查后内容变化无法由树证明安全。即使 `clear` 也始终返回 `captureSafe:false`。真实应用不得据此自动开放截图。

失败使用 `{"ok":false,"error":"..."}`。常见值包括 `denied`、`invalid-request`、`stale-target`、`stale-element`、`not-visible`、`occluded`、`not-foreground`、`not-focused`、`not-enabled`、`read-only`、`protected`、`unsupported`、`caret-unavailable`、`desktop-unavailable`、`cancelled` 和 `timeout`。进程预算 5 秒。已送至提供方的 COM 调用不能承诺回滚，写请求可能另带 `uncertain:true`。此时先复核状态，禁止自动重发。主机不应记录请求文本、完整树、控件值或原生句柄。

构建片段及合成测试命令见[模块测试](../../../../tests/e2e/uia/README.md)。
