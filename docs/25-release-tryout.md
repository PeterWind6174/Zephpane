# Zephpane 试用与回退

2026-12-22 · v1.6 · Mac → Windows 11 · [候选包 phase1-41dbe3058ad6](../dist/phase1-41dbe3058ad6/) · [SHA-256](../dist/phase1-41dbe3058ad6/SHA256SUMS)

## 先连接

- **Windows**　开发机已升级。其他电脑核对来源和摘要后打开[未签名安装向导](../dist/phase1-41dbe3058ad6/windows/ZephpaneSetup-phase1-41dbe3058ad6.exe)。新装默认关闭，请在「设备」开启「允许本机被控」。也可单独使用[便携版](../dist/phase1-41dbe3058ad6/windows/Zephpane-phase1-41dbe3058ad6-win-x64.zip)。
- **Mac**　退出旧版，打开[新版应用](../dist/phase1-41dbe3058ad6/mac/Zephpane.app)或[磁盘映像](../dist/phase1-41dbe3058ad6/mac/Zephpane-phase1-41dbe3058ad6-mac-arm64.dmg)。本版仅有临时签名，未公证。选「我的设备」连接，遇到钥匙串提示请本人处理后重试。单次连接可用标准融合，无法验证下列本人设备专属功能。

## 重点试四步

1. **窗口唤回**　闲置后在资源管理器、记事本和浏览器间切换，双击文件夹应一次生效。本版增加了前台激活重试。
2. **高清还原**　在「应用 → 窗口」记下尺寸。选「设备 → 高清融合 → 虚拟副屏」，拖宽资源管理器，试记事本「另存为」后取消。断开重连应直进高清，切回标准等一秒再比尺寸。本版在还原后 200 和 500 毫秒复查尺寸，纠正 DPI 变化造成的缩小。
3. **整屏与声音**　点虚拟屏旁的「整屏」，试「设置 → 显示 → 匹配 Mac 比例」与 HDR 画面。播放声音后断开，检查分辨率、缩放与 Windows 原静音状态。
4. **隐私屏**　从菜单栏或整屏工具栏开启，确认 Mac 有画面、Windows 实体屏已遮挡。本机按 `Ctrl+Alt+P` 退出。切安全桌面会撤销遮罩。

**12 月 22 日用户验收**　窗口唤回、整屏与声音通过。公网高清融合未生效，尺寸还原待验。隐私屏未找到入口。WOL、手机热点、物理断网未测。[晚间待办](28-public-session-feedback.md) · [此前实测](27-mac-win-graduation-plan.md#三执行进度) · [自建](../server/deploy/README.md)

## 回退

保存并断开，退出 Mac 客户端，在 Windows 管理员 PowerShell 运行下列命令，再打开 [上一版 Mac](../dist/phase1-e7b8490f76d4/mac/Zephpane.app)。另保留 [5b274cf47025](../dist/phase1-5b274cf47025/) 和 [7fb30e09244c](../dist/phase1-7fb30e09244c/)。

```powershell
& "$env:ProgramFiles\Zephpane\Manage-ZephpaneService.ps1" -Action Rollback
```
