# Zephpane

Zephpane 是开发中的跨平台远程桌面项目。当前主线是从 Mac 控制 Windows 11。新设备默认使用标准融合，Windows 应用和 Mac 应用可以并排工作。也可以切到整屏、选择显示器。「我的设备」会记住上次使用的标准融合、高清融合或整屏视图。

## 下载与首次连接

[Zephpane v0.1.0 · 发行说明](https://github.com/PeterWind6174/Zephpane/releases/tag/v0.1.0) · [SHA-256 校验清单](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/SHA256SUMS) · [官网源码与预览](website/README.md)

| 设备 | 下载 | 首次使用 |
| --- | --- | --- |
| Mac · Apple 芯片 | [DMG](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/Zephpane-phase1-2f233acc94d1-mac-arm64.dmg) 或 [ZIP](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/Zephpane-mac-arm64.zip) | 将 Zephpane 拖入「应用程序」，从这里连接 Windows |
| Windows 11 · x64 | [安装向导](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/ZephpaneSetup-phase1-2f233acc94d1.exe) 或 [便携版](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/Zephpane-phase1-2f233acc94d1-win-x64.zip) | 开启「允许本机被控」，在「设备」里点「添加设备」 |
| 自建服务 · 可选 | [Linux x64](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/zephpane-server-0.1.0-x86_64-unknown-linux-musl.tar.gz) 或 [Mac ARM64](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/zephpane-server-0.1.0-aarch64-apple-darwin.tar.gz) | Linux 可按[部署指南](server/deploy/README.md)配置账号与中继。Mac 包用于[本机运行](server/README.md#启动一个实例) |

同一局域网内无需账号或服务器。在 Mac 选择「设备 → 添加设备 → 附近设备」，选中 Windows 电脑，输入配对码或在 Windows 上确认。选「控制」后即可打开远程应用。Mac 版使用开发签名，尚未公证。Windows 安装程序未签名。下载后请先核对上方校验清单。

## 窗口融合与整屏

从 Mac 连接 Windows 后，你可以从远程应用列表启动记事本，也可以接着使用已经打开的浏览器。进入融合模式，两块 Windows 显示器上的应用窗口都能出现在 Finder 旁边，黑名单中的应用除外。记事本、浏览器和计算器各有自己的 Mac Dock 入口，沿用 Windows 原图标。点击浏览器，只将浏览器带到前台；从标签栏拖出一个新窗口，它仍归在浏览器图标下。

融合模式尝试将「打开方式」等系统选择框居中显示，不为选择框增加 Dock 图标，也不显示 Windows 通知气泡。若弹窗被挡，可在「设备」或「应用」点「显示弹窗」，或在 Mac 菜单栏快捷面板点「显示 Windows 弹窗」。找不到时可用「临时查看」检查对应屏幕。

在 Mac 上移动或最小化融合窗口，只改变本地布局。拖边调整大小时，Windows 应用按新尺寸重新排版，Mac 跟随呈现。关闭窗口、保存文档和退出应用都遵循远端应用自身的行为。

使用高清融合时，在「设备」中选择一块已启用的虚拟副屏。自动档根据当前 Mac 屏幕选择副屏支持的分辨率和缩放，也可选 125%、150%、175% 或 200%。只调整已确认的独立虚拟副屏。若无法安全切换，会保留原显示参数并提示。选择「切回标准融合」或断开时，应用会尝试恢复迁入前的窗口和显示设置。切换时设备页和菜单栏显示进度。若仍有窗口待还原，等 Windows 完成调整后在设备页点「重试还原」。详细诊断中可查看上次屏幕调整耗时。旧的自建账号配对首次申请窗口布局时，需要 Windows 本人确认一次。若回退标准融合，客户端会提示原因。实测经公网 TURN UDP 重新连入高清，再切回标准后，资源管理器和记事本均恢复至原尺寸。

在「我的设备」中以融合模式控制已安装 Zephpane 服务的电脑，右键「应用」或「Windows 开始」中的程序，选择「以管理员身份运行」。支持此操作的程序由 Windows 请求授权。取消后不会改用普通方式启动。

融合时按 `⌥ Space` 打开 Windows 开始菜单，再按一次收起。直接捏合会缩放 Windows 应用里的内容，按住 `⌥` 捏合则在 Mac 上缩放当前画面。用鼠标时，可以在「窗口」菜单选择「在 Mac 上放大」或「在 Mac 上缩小」。整屏可点击「1:1」查看原始像素，按住 `⌥` 拖动查看放大后的其他区域。

「我的设备」下使用人工控制时，可在「设置 → 显示 → 整屏分辨率」选择「匹配 Mac 比例」。整屏默认保留原分辨率，也可从「设备」直接选虚拟屏。单独使用一块虚拟主屏时沿用 Windows 当前设置。

「Windows 隐私屏」默认关闭，可在 Mac 菜单栏或整屏工具栏切换。只有本人设备的人工控制会话可用，不可用时查看开关旁的说明。点击开关不依赖快捷键。Windows 用户可在「设置 → 接入设置」关闭「允许本人设备开启隐私屏」。Windows 本机可在快捷键可用时按 `Ctrl+Alt+P` 退出。切安全桌面或断开时撤下遮罩。首次使用请在 Windows 实体屏前核实遮挡效果。

## 试用版与回退

**本机开发和验收**统一从 `~/Applications/Zephpane.app` 启动。换版、在场授权与回退见[固定应用流程](docs/10-computer-use.md)。下列发行包供单独安装或分发，开发机上避免同时打开第二份 Zephpane。

第一版定稿为 [phase1-2f233acc94d1](https://github.com/PeterWind6174/Zephpane/releases/tag/v0.1.0)，Mac 和 Windows 开发机已同步。GitHub Release 和自建更新通道独立发布。开发 Mac 继续使用[固定应用和原签名](docs/10-computer-use.md)。另见[安装与回退](docs/25-release-tryout.md)、[校验值](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/SHA256SUMS)和[日用版进度](docs/33-personal-release.md)。

- **Mac**　从 [DMG](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/Zephpane-phase1-2f233acc94d1-mac-arm64.dmg) 拖入「应用程序」，也可解压 [ZIP](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/Zephpane-mac-arm64.zip)。仅适用于 Apple Silicon，使用 Apple Development 签名，未公证。首次连接旧配对时请留意钥匙串提示。若超时，先处理提示再重试。「仅连接这一次」需 Windows 确认，无法使用本人设备专属功能。
- **Windows 11 x64**　退出便携版后，核对摘要并双击[安装向导](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/ZephpaneSetup-phase1-2f233acc94d1.exe)。可安装、升级、修复或卸载。另有[独立卸载程序](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/ZephpaneUninstall-phase1-2f233acc94d1.exe)。两份 EXE 均未签名。安装版注册自动启动服务和本程序的本地子网规则。首次安装默认关闭接入，可在完成页或「设备」中主动开启「允许本机被控」。[便携版](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/Zephpane-phase1-2f233acc94d1-win-x64.zip) 解压后运行 `Start-Host.cmd`，请勿与安装版同时运行。安装版可在 Windows 设置页选择「清理旧版本缓存」，保留当前版和可回退版本。
- **新版入口**　点头像或「设置 → 账号」管理自建服务。同账号设备自动出现，点「连接设置」可为单台设备选择线路和视图。临时协助与连接体检各有独立页面。整屏工具栏可折叠，状态条可隐藏。用工具栏切换显示器、打开键盘菜单或调整画质，按 Esc 收起菜单。窄窗口中的部分操作移至「更多」。融合时用 Mac 菜单栏面板。Windows 安装向导和自建管理台已更新，自建实例可参考[部署指南](server/deploy/README.md)。
- **日常使用**　在「设备」里分组、筛选和排序。展开连接设置可查看最近的响应时间。「应用」里可保存工作区和启动顺序，按内置屏和外接屏分别记录排列。重启后在「设备 → 继续工作」选择工作区。整屏时可选「切到融合并恢复」。「窗口设置」可查看实际帧率和发送上限，移动窗口并设置应用偏好。
- **访达打开方式**　连接自己的 Windows 电脑后，在「文件 → 文档 → 打开偏好」选择或输入后缀，搜索应用，选好处理方式并保存。点「添加到打开方式」后，在访达右键匹配的单个文件，选「Word · WindPC」这类专用入口即可按保存的规则打开。Mac 默认应用不变。「移除」只撤下入口，「忘记」连偏好一起删除。选择通用 Zephpane、多个文件或 Visual Studio 方案仍需确认。方案只传所选文件。
- **文件去向**　「在 Windows 留一份」保存独立副本。「放到临时文件夹」可在「设置 → 常用 → 访达打开方式」选择保留时间，默认从不清理。「编辑后取回 Mac」在支持的个人设备上使用默认交换目录并保持连接，保存并关闭 Windows 文档后自动备份并更新 Mac 原件。两边都改过会保留两份。断线重连后可在「文件 → 文档」取回副本并核对。
- **检查更新**　在「设置 → 高级」检查自建服务发布的版本。Mac 可让已配对的个人 Windows 设备检查并下载安装包。安装需 Windows 本机确认。关闭向导后可重试，签名清单过期后需重新检查。开发 Mac 继续按固定应用流程换版。
- **连接**　首次就近配对，在 Windows 点「添加设备」，在 Mac 选附近设备并输入六位码，或在 Windows 点允许。以后在「我的设备」中选控制或观看。登录账号后仍可发现附近设备，Windows 专用和公用网络都支持本地子网直连。访客 Wi-Fi 若隔离客户端，跨网可经账号服务协商点对点连接或中继。断开远控保留有效的账号登录，返回设备列表失败时自动重试。临时协助按次授权，Agent 默认关闭。
- **快捷面板**　左击 Mac 菜单栏 Zephpane 图标或主窗口上方的连接状态，切换融合与整屏、声音、帧率、色度和 HDR，也能唤起可识别的 Windows 托盘应用。右击菜单栏图标保留完整命令。显示器和编解码能力会限制实际画质。
- **画质**　默认自动编码、4:2:0、自动帧率与自动 HDR。局域网 UDP 优先 60 fps。SDR 优先 H.264 硬编，两端支持 HDR 时优先 HEVC 10 位。最多同时使用六路硬编，驱动资源不足时会回退。4:2:2 或 4:4:4 使用 VP9 软件编码。需要软件编码时会先请你确认，互斥或不支持的选项会说明原因并保留原设置。可在「设置 → 常用 → 画质与性能 → 详细诊断」核对每路编码和延迟。在「画面与声音」展开窗口的「传输详情」后，静止画面会显示原图确认和重试次数。窗口被遮挡后重新出现，双方确认原图相同时继续显示。前台 SDR 画面不再变化且确认超时，发送端有余量时会重试一次。
- **声音**　获声音授权的个人控制默认由 Mac 播放，Windows 本机暂时静音。两项可分别调整。停听或断开后恢复原设备静音状态。输出设备由 macOS 管理，队列出错时会尝试自动重建。「文件 → 声音」显示接收电平。
- **意外中断**　在「设置 → 接入设置 → 连接恢复」管理本人的设备。短时重连会重新核验设备和授权，优先恢复原视图。控制暂停时不会重放旧的键鼠事件。「详细诊断」区分连接中断、心跳缺失与回执缺失。
- **合盖与开盖**　Mac 进入系统睡眠时断开，唤醒后仅为已验证的「我的设备」短时重试原视图。主动断开不会触发重连，Windows 不会因此锁屏。外接显示器保持 Mac 唤醒时不会触发睡眠流程。
- **文件**　从访达拖到融合资源管理器，或把文本文件拖到记事本。拖到 Zephpane 双栏文件页时，顶部会显示 Windows 目标目录，文件按原名复制，重名保留副本。要改用应用打开，点「发送并打开…」确认实际目录和应用。双栏之间也能直接拖放，按 Esc 取消。
- **查看进度**　浮窗和 Mac 菜单栏用 ↑ 表示发送、↓ 表示接收。传输时可以看当前文件的预计剩余时间。资源管理器确认投递后可核对是当前目录还是子文件夹。双栏复制完成后，可从浮窗直接点「定位文件」。关闭浮窗不影响传输。复制完成后点文件名查看详情，可在双栏中定位当前会话的副本。从资源管理器拖出时，如果系统还在准备文件，可从出现的提示上继续拖到访达，也可点提示选择保存目录。文件页的复制中断后，重连并按提示核验原文件。若提示未确认送达，请先检查目标目录。拖入应用、粘贴和写回不会自动重放。也可在远端按 `⌘C`，待菜单栏提示后到访达按 `⌘V`。
- **自建**　参照[部署指南](server/deploy/README.md)，从 [Linux x64 包](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/zephpane-server-0.1.0-x86_64-unknown-linux-musl.tar.gz) 选择 systemd 或 Docker Compose。两端在账号服务器地址栏粘贴向导生成的 `zephpane://` 链接，核对地址与公钥再登录。
- **恢复**　两台开发机只保留这一版。开发 Mac 按[固定路径换版](docs/10-computer-use.md#每次换版)恢复同版签名归档。Windows 如需修复，使用上面的安装向导。下次升级后的回退方法见[试用指南](docs/25-release-tryout.md#回退)。本地发行包、签名归档和构建目录不随 Git 分发。

<details>
<summary>开发机本地发行目录（仅封包后可用）</summary>

[构建 phase1-2f233acc94d1](dist/phase1-2f233acc94d1/) · [本地校验值](dist/phase1-2f233acc94d1/SHA256SUMS)

- Mac 封包检查用 [应用包](dist/phase1-2f233acc94d1/mac/Zephpane.app)、[DMG](dist/phase1-2f233acc94d1/mac/Zephpane-phase1-2f233acc94d1-mac-arm64.dmg) 与 [ZIP](dist/phase1-2f233acc94d1/mac/Zephpane-mac-arm64.zip)。
- Windows 封包检查用 [安装向导](dist/phase1-2f233acc94d1/windows/ZephpaneSetup-phase1-2f233acc94d1.exe)、[卸载器](dist/phase1-2f233acc94d1/windows/ZephpaneUninstall-phase1-2f233acc94d1.exe) 与 [便携 ZIP](dist/phase1-2f233acc94d1/windows/Zephpane-phase1-2f233acc94d1-win-x64.zip)。
- 自建服务封包检查用 [Linux x64](dist/phase1-2f233acc94d1/server/zephpane-server-0.1.0-x86_64-unknown-linux-musl.tar.gz) 与 [Mac ARM64](dist/phase1-2f233acc94d1/server/zephpane-server-0.1.0-aarch64-apple-darwin.tar.gz)。

</details>

[构建与启动](BUILD.md) · [历次结果](tests/e2e/RESULTS.md) · [文档索引](docs/README.md)

## 平台顺序

先完成 Mac 控制 Windows，再完成 Windows 控制 Mac。随后让 Linux 能控制这两个平台；以 Linux 为被控端的方向排在最后，按桌面环境分别验证。[总体计划](docs/04-master-plan.md) · [开发技术栈](docs/05-development-stack.md)

## 仓库导航

| 路径 | 职责 |
| --- | --- |
| [endpoints/](endpoints/) | 三个平台的原生端点。各平台的 `host/` 负责采集与输入，`viewer/` 负责窗口呈现与事件路由 |
| [session-core/](session-core/) | 端点共用的协议实现、授权、传输和会话状态 |
| [server/](server/) | 设备配对、信令、中继凭据和自建部署 |
| [website/](website/README.md) | 简中、繁中和英文官网，含交互演示、兼容性与下载指南 |
| [tests/e2e/](tests/e2e/) | 跨端验收场景 |
| [文档索引](docs/README.md) | 架构参考、文档版本和完成情况 |
| [协作规范](AGENTS.md) | 模块归属、改动范围和验证要求 |

## 许可

服务端、自建部署文件及项目文档采用 Apache-2.0，允许企业自建和商业使用。端点与共享会话库的源码按 PolyForm Noncommercial 1.0.0 公开，个人非商业使用和条款所列的教育、公益、政府等机构使用均在许可范围内。企业将端点用于商业业务需另行取得授权，可通过仓库 Issues 联系维护者。各目录及第三方材料的适用条款见[许可说明](LICENSE)。
