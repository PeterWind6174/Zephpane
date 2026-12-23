# Zephpane 试用与回退

2026-12-23 · v1.7 · Mac → Windows 11 · [底盘包 phase1-f4da4653b514](../dist/phase1-f4da4653b514/) · [SHA-256](../dist/phase1-f4da4653b514/SHA256SUMS)

## 直接试用

- **Mac**　按 `⌘Q` 退出旧版后，打开一份[成品应用](../dist/phase1-f4da4653b514/mac/Zephpane.app)或从 [DMG](../dist/phase1-f4da4653b514/mac/Zephpane-phase1-f4da4653b514-mac-arm64.dmg) 安装。临时签名，未公证。系统若询问钥匙串权限，请本人确认。等候超时可点「恢复登录」，无需先退出账号。
- **Windows**　开发机已升级。其他电脑用[图形向导](../dist/phase1-f4da4653b514/windows/ZephpaneSetup-phase1-f4da4653b514.exe)安装或升级。新装默认关闭「允许本机被控」。[便携版](../dist/phase1-f4da4653b514/windows/Zephpane-phase1-f4da4653b514-win-x64.zip)与安装版择一运行。Windows 安装包未签名，请先核对摘要。
- **连接**　两端同一自建账号，在「设备」选「自动 → 控制」。同网优先直连，外网自动选择点对点或中继。点「断开」后可继续选设备。账号过期或已撤销时请重新登录。

## 还需要现场确认

1. **隐私屏优先**　连接本人设备，从菜单栏或整屏工具栏点「Windows 隐私屏」。上次未收到开启确认。在现场确认前请勿依赖遮挡。若没勾上，记下开关旁的提示即可。若开启，核对 Windows 实体屏遮挡、Mac 画面正常。分别试本机 `Ctrl+Alt+P`、进入安全桌面、断开连接，三次都应解除遮挡，断开不锁屏。
2. **视频与拖放**　播放一小段视频，切换融合与整屏，看 Mac 是否停顿。切回有文件权限的融合会话，从 Finder 拖两份测试文本到资源管理器的测试目录和记事本，检查前者出现文件、后者打开内容。
3. **无账号直连**　留到有人在场时用独立测试配置配对，核对整屏首帧、只看与标准融合重连，再移除临时信任。日常账号无需退出。

此前用户已确认窗口唤回、整屏与声音。本轮同账号局域网直连和公网 TURN UDP 均已实测。高清重连后切回标准，资源管理器恢复至原尺寸。记事本菜单未见黑框，多次断开后账号仍在线。

[本轮实测与尚待核实项](29-stabilize-and-latency-plan.md#实机验收) · [反馈清单](28-public-session-feedback.md) · [自建部署](../server/deploy/README.md)

## 回退

保存工作，断开并退出 Mac 客户端。在 Windows 管理员 PowerShell 执行以下命令，再打开[上一版 Mac](../dist/phase1-91bff8161837/mac/Zephpane.app)。[5b274cf47025](../dist/phase1-5b274cf47025/) 与 [7fb30e09244c](../dist/phase1-7fb30e09244c/) 仍保留。

```powershell
& "$env:ProgramFiles\Zephpane\Manage-ZephpaneService.ps1" -Action Rollback
```
