# Zephpane

Zephpane 是开发中的跨平台远程桌面项目。当前主线是从 Mac 控制 Windows 11。新设备默认使用标准融合，Windows 应用和 Mac 应用可以并排工作。也可以切到整屏、选择显示器，下次连接时沿用这台设备的整屏或标准融合视图。

## 窗口融合与整屏

从 Mac 连接 Windows 后，你可以从远程应用列表启动记事本，也可以接着使用已经打开的浏览器。进入融合模式，两块 Windows 显示器上的应用窗口都能出现在 Finder 旁边，黑名单中的应用除外。记事本、浏览器和计算器各有自己的 Mac Dock 入口，沿用 Windows 原图标。点击浏览器，只将浏览器带到前台；从标签栏拖出一个新窗口，它仍归在浏览器图标下。

在 Mac 上移动或最小化融合窗口，只改变本地布局。拖边调整大小时，Windows 应用按新尺寸重新排版，Mac 跟随呈现。关闭窗口、保存文档和退出应用都遵循远端应用自身的行为。

融合时按 `⌥ Space` 打开 Windows 开始菜单，再按一次收起。直接捏合会缩放 Windows 应用里的内容，按住 `⌥` 捏合则在 Mac 上缩放当前画面。用鼠标时，可以在「窗口」菜单选择「在 Mac 上放大」或「在 Mac 上缩小」。整屏可点击「1:1」查看原始像素，按住 `⌥` 拖动查看放大后的其他区域。

## 试用版与回退

[五分钟试用](docs/23-morning-tryout.md) · [下载文件校验值](dist/phase1-5b274cf47025/SHA256SUMS)

当前双端同版试用包为 [`phase1-5b274cf47025`](dist/phase1-5b274cf47025/)。Mac 和 Windows 请使用相同构建号。

- **Mac**　打开 [DMG](dist/phase1-5b274cf47025/mac/Zephpane-phase1-5b274cf47025-mac-arm64.dmg)，把 Zephpane 拖入「应用程序」，或直接运行 [Zephpane.app](dist/phase1-5b274cf47025/mac/Zephpane.app)。本机使用 Apple Development 签名，未公证。
- **Windows**　完整解压[安装版](dist/phase1-5b274cf47025/windows/Zephpane-phase1-5b274cf47025-setup-win-x64.zip)，双击 `Install-ZephpaneService.cmd`。升级也用此入口。可在「已安装的应用」卸载。只想临时使用时，请在退出安装版后解压[便携版](dist/phase1-5b274cf47025/windows/Zephpane-phase1-5b274cf47025-win-x64.zip)，运行 `Start-Host.cmd`。
- **连接**　Windows 打开「允许本机被控」。从 Mac「我的设备」选择电脑，点击远程控制或仅观看。首次配对，在 Windows 点「添加 Mac」，在 Mac 选择附近的电脑，输入 Windows 显示的六位码，也可在 Windows 端点允许。若 Windows 提示公用网络，可用账号或可信专用网络连接。现用公网服务首次仍需配对。Mac 出现钥匙串提示时，请核对应用后决定是否允许。临时用一台电脑时，可在「附近设备」或「手动连接」勾选「仅连接这一次」。临时协助单独授权，Agent 默认关闭。
- **常用电脑**　关闭主窗口后，点 Mac 菜单栏的 Zephpane，在「我的设备」下选一台已记住的个人电脑。菜单按已有授权提供标准融合、整屏或仅观看，最多列三台，固定的优先。完整设备列表和首次配对仍在主窗口。
- **复制文件**　个人设备上，在远端窗口按 `⌘C`，等 Mac 菜单栏提示可粘贴，再到访达按 `⌘V`。如果是在 Windows 本机复制，先点 Mac 菜单栏的 Zephpane，选择「准备在访达粘贴」。单次最多 32 项、合计 512 MiB，更多文件可用「文件」页传输。
- **回退**　保存工作，断开会话并退出两端。专用测试机可双击 `%USERPROFILE%\ZephpanePhase1\round5\releases\Return-to-09244c.cmd`，按 Y 确认，脚本会卸载安装版并启动旧便携版。其他 Windows 电脑请先卸载安装版，再使用 [`dist/phase1-7fb30e09244c`](dist/phase1-7fb30e09244c/) 内成对的 Mac 应用和 Windows 便携包。保留原始版本和个人配置，参见[第五轮交付](tests/e2e/2026-12-16-round5-handoff.md)。

[本轮进度](docs/22-codex-resume-plan.md) · [构建与启动](BUILD.md) · [历次结果](tests/e2e/RESULTS.md) · [第三轮交付记录](tests/e2e/2026-12-15-handoff.md)

## 平台顺序

先完成 Mac 控制 Windows，再完成 Windows 控制 Mac。随后让 Linux 能控制这两个平台；以 Linux 为被控端的方向排在最后，按桌面环境分别验证。[总体计划](docs/04-master-plan.md) · [开发技术栈](docs/05-development-stack.md)

## 仓库导航

| 路径 | 职责 |
| --- | --- |
| [endpoints/](endpoints/) | 三个平台的原生端点。各平台的 `host/` 负责采集与输入，`viewer/` 负责窗口呈现与事件路由 |
| [session-core/](session-core/) | 端点共用的协议实现、授权、传输和会话状态 |
| [server/](server/) | 设备配对、信令、中继凭据和自建部署 |
| [tests/e2e/](tests/e2e/) | 跨端验收场景 |
| [文档索引](docs/README.md) | 架构参考、文档版本和完成情况 |
| [协作规范](AGENTS.md) | 模块归属、改动范围和验证要求 |

## 许可

服务端、自建部署文件及项目文档采用 Apache-2.0，允许企业自建和商业使用。端点与共享会话库的源码按 PolyForm Noncommercial 1.0.0 公开，个人非商业使用和条款所列的教育、公益、政府等机构使用均在许可范围内。企业将端点用于商业业务需另行取得授权，可通过仓库 Issues 联系维护者。各目录及第三方材料的适用条款见[许可说明](LICENSE)。
