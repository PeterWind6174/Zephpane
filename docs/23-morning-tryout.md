# Zephpane 早安试用 · 12 月 21 日

## 1　打开同版应用

成品目录 [dist/phase1-5b274cf47025/](../dist/phase1-5b274cf47025/)

- **Mac**　先在菜单栏选「退出 Zephpane」，关闭旧开发版。打开 [mac/Zephpane.app](../dist/phase1-5b274cf47025/mac/Zephpane.app)，或从 [DMG](../dist/phase1-5b274cf47025/mac/Zephpane-phase1-5b274cf47025-mac-arm64.dmg) 拖入「应用程序」。本机 Apple Development 签名，未公证。
- **Windows**　测试机已升级，服务自启，工作台就绪。从开始菜单打开即可。其他电脑请完整解压 [安装版 ZIP](../dist/phase1-5b274cf47025/windows/Zephpane-phase1-5b274cf47025-setup-win-x64.zip)，双击 `Install-ZephpaneService.cmd`。[便携版](../dist/phase1-5b274cf47025/windows/Zephpane-phase1-5b274cf47025-win-x64.zip) 请单独运行。

## 2　五分钟试一圈

1. **Windows**　打开「允许本机被控」。走查时该开关关闭，Wi-Fi 标为公用。找不到电脑时，可用账号连接，或仅在可信网络上改为专用。现用公网服务首次仍需配对。
2. **Mac**　在「我的设备」选「标准融合」。新配对先在 Windows 点「添加 Mac」，再在 Mac 选附近设备，输入 Windows 显示的六位码或在 Windows 点允许。钥匙串若有提示，请核对应用。
3. **办公**　按 `⌥ Space` 或点 Dock 的 Windows 图标，搜 `jsb` 回车，输入中文，拖动和缩放记事本。把截图粘到画图。从菜单栏选「返回整屏」，滚动文档，再选「进入融合」。
4. **文件**　用已授权的个人设备，在远端资源管理器选小文件按 `⌘C`，看到「访达可粘贴」后到访达按 `⌘V`。断开再从菜单栏重连，看看窗口位置。

## 3　改进与验证

改进了配对、首帧、菜单搜索、布局记忆和同名文件处理。两台真机通过 Wi-Fi 直连跑通硬编硬解，专用剪贴板图片和文件均双向传输成功。真人走查停在连接，实际输入与滚动、开始菜单固定项顺序、粘贴和副屏观感待试。UAC、管理员窗口与锁屏沿用协作者验收，本轮未复测。

## 4　回退到 09244c

保存工作，退出两端。Windows 打开 `%USERPROFILE%\ZephpanePhase1\round5\releases`，双击 `Return-to-09244c.cmd`，按 Y 卸载安装版并启动旧便携版。Mac 打开[对应旧版](../dist/phase1-7fb30e09244c/mac/Zephpane.app)。旧版仅支持已登录桌面。回退预检通过，未实际卸载。
