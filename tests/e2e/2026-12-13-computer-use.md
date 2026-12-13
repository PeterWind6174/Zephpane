# 候选包现场复测

2026-12-13 · 上海 · Mac 控制 Windows 11 · 双端 `phase1-29fb5edafa0a`

用户已明确同意用 Computer Use 代测及专用样本的真实写回。仅测试单次会话，未授予 30 天信任。UU 用于检查和操作 Windows 一侧，Mac 端检查实际应用、代理、辅助功能及界面。自动测试、现场操作和需要人判断的部分区分记录。[完整交付](2026-12-13-handoff.md) · [人工清单](2026-12-13-acceptance.md) · [夜间实测](2026-12-13-trials.md)。

## 写回、冲突与撤权 H7/H8

- `p8wb01` 于 11:13 至 11:14 完成。之前 `p6fui01` 的自动审批拒绝与 `p6fui02` 只读测试保留在夜间实测。此次在用户明确指定仅限两端 Zephpane 专用样本后重试。Windows 使用全新状态目录和默认 Exchange，唯一输入是本轮独有的 Sample.txt。Mac 使用本轮构建的 QtTest、真实 Viewer、TransferCenter 和独立临时目录。仅替换测试入口，应用包和主机保持原样。
- Computer Use 在真实 Windows 界面核对两组代码。只勾选整屏桌面、发送文件、接收文件和允许写回，主机记录 `grants=12289`。无远程输入、应用启动、文件移除、打开文档或其他共享。选中实际 `host/udp` 直连。
- Mac 两次下载初始样本，核对内容和本次唯一标记后分别修改。首次正常替换并产生恢复凭据，另一份按旧版本写回时另存。Mac 将三份文件下载至第三目录，逐字节复核。Windows 在会话结束后独立检查文件名、长度、内容与 SHA-256。原件备份 51 B，`c448919f3ab96f0cc0f29c5df6bae7c75337c5c309d2a112116404f351eaaf14`。第一份修改 58 B，`9f5dc0630d7d9a26618c0e19d73a021d326e7b35bebc04c1cdf7c17c75abc585`。第二份冲突副本 58 B，`ea3c943f127858d858f10d79af2813de899c40906dc85ddee13e16ce67beac08`。
- Computer Use 从 Windows 点击「停止数据共享」。主机记录 `data=revoked`，Mac 仍有桌面会话，目录和历史已清空，重新打开、使用旧写回和恢复凭据、继续上传均被拒绝。退出后两端返回 0。复测包含两份基于同一底稿的修改。尚未据此认定办公软件真实编辑、Finder 送入或手动恢复已通过。
- 自动测试用 `viewer_test scopedWriteback transferCenter`，含两项初始化及清理共 4 项通过。现场专用 `viewer_test liveWriteback` 共 3 项通过，47.512 秒。复现方法见 [BUILD.md](../../BUILD.md)。原始记录 `mac-p8wblocal01.log`、`p8wb01-mac.log` 和 Windows `p8wb01.log`。日志仅保留在测试目录。

## 双端原生工作区 gmorning01

- Windows 以测试状态目录运行 `ZephpaneHost.exe --workspace state`，两端均为已交付二进制。主屏 2560×1440、96 DPI、(0,0)，Zako 屏 3024×1890、144 DPI、(0,1440)。Mac 点击「等待连接」，Windows 只填 IPv4 时补全默认端口 48730。第一轮从 Mac 模拟点「不一致」，Windows 记录 `consent=abandoned`。第二轮在 Windows 拒绝，主机记录 `consent=denied`，Mac 提示对端断开。两次均无授权。再次监听成功，指纹刷新，第三次双方核对后只允许默认办公四项，`grants=15`。Mac 看到桌面代理及两个显示器。未创建长期信任。
- Mac 主屏点击 Edge 任务栏，按原生选择器切换至副屏。主机旧主屏移动被拒，副屏实际收到 3024×1890，显示 150%。副屏的 Edge 本地测试页计数从 2 增到 3，右键菜单复制该标签。复制页计数从 0 增到 1，文本框 Ctrl+A 后输入 531，再隔十余秒按 9，得到 5319。原来两个未保存的记事本标签保留。用 Computer Use 的一次拖动暂未拖出新窗。主机收到 down、一次 move、up，三项都确认，页面当时仍有五个标签。
