<h1 align="center">
  <a href="https://zephpane.ditch-raga-4j.workers.dev/"><img src="website/public/media/zephpane.svg" alt="" width="68"></a><br>
  Zephpane
</h1>

<p align="center">
  <strong>在 Mac 上打开 Windows 应用</strong><br>
  把另一台电脑的记事本放在访达旁边，从 Dock 切换应用，也能随时切回完整的 Windows 桌面。
</p>

<p align="center">
  <a href="https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/Zephpane-phase1-2f233acc94d1-mac-arm64.dmg"><img src=".github/assets/download-mac.svg" alt="下载 Mac 版 · Apple 芯片 · DMG" width="228"></a>
  <a href="https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/ZephpaneSetup-phase1-2f233acc94d1.exe"><img src=".github/assets/download-windows.svg" alt="下载 Windows 11 x64 安装向导 · EXE" width="228"></a>
</p>

<p align="center">
  <a href="https://zephpane.ditch-raga-4j.workers.dev/"><strong>官网</strong></a> · <a href="https://zephpane.ditch-raga-4j.workers.dev/zh-hans/guide/">上手指南</a> · <a href="https://github.com/PeterWind6174/Zephpane/releases/tag/v0.1.0">v0.1.0</a> · <a href="https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/SHA256SUMS">SHA-256</a>
</p>

[![窗口融合示意图。左侧是 Windows 文件资源管理器，中间是记事本，右侧是 Mac 访达，底部 Dock 可以分别切换应用。](website/public/media/fusion.jpg)](https://zephpane.ditch-raga-4j.workers.dev/zh-hans/#fusion)

<p align="center">
  <a href="https://zephpane.ditch-raga-4j.workers.dev/zh-hans/#fusion">在官网试试整屏与窗口融合 ↗</a>
</p>

## 第一次连接

准备一台 **Apple 芯片 Mac** 和一台 **Windows 11 x64 电脑**，各装对应版本。两台电脑连上同一个局域网就能配对，无需注册账号。

1. **在 Windows 上允许连接。** 运行安装向导，开启「允许本机被控」，在「设备」页点「添加设备」，记下六位配对码。
2. **在 Mac 上配对。** 打开 DMG，把 Zephpane 拖进「应用程序」并启动。在「设备 → 添加设备 → 附近设备」选中 Windows 电脑，输入配对码。
3. **打开第一个窗口。** 在「我的设备」点「控制」，从「应用」打开记事本。试着把它拖到访达旁边，再按 <kbd>⌥</kbd> + <kbd>Space</kbd> 打开 Windows 开始菜单。

<p align="center">
  <a href="website/public/media/mac.webp"><img src="website/public/media/mac.webp" width="49%" alt="Mac 设备页原型，在我的设备中选择书房工作站并点击控制"></a>
  <a href=".github/assets/apps.webp"><img src=".github/assets/apps.webp" width="49%" alt="应用页原型，搜索、固定或启动 Windows 上的程序"></a>
  <br>
  <sub>界面原型 · 从「设备」选电脑，从「应用」选程序。点图可放大。</sub>
</p>

## 两台电脑，一起用

### 用 Windows 版 Word 编辑 Mac 上的文档

会议纪要在 Mac 上，Word 装在书房的 Windows 电脑上。连上这台电脑，在「文件 → 文档 → 打开偏好」为 `.docx` 选择 Word 和「编辑后取回 Mac」，再点「添加到打开方式」。

以后在访达右键点这份文件，就能选书房电脑上的 Word。保持连接，在 Word 里**保存并关闭**文档，Zephpane 会备份并更新 Mac 上的原件。两边都改过时，两份都会保留。[看看文档怎么往返 ↗](https://zephpane.ditch-raga-4j.workers.dev/zh-hans/#documents)

### 在两个窗口之间拖文件

把访达里的资料拖进 Windows 资源管理器，也可以把文件拖回 Mac。一次要搬很多文件时，打开「文件」双栏视图，选好两边的目录再拖放。传完点「定位文件」，就能找到刚收到的副本。[试试双向拖放 ↗](https://zephpane.ditch-raga-4j.workers.dev/zh-hans/#files)

### 接着上次的工作

在「应用」里把常用程序存为工作区，排好启动顺序。Mac 内置屏和外接屏可以各存一套窗口布局。下次从「设备 → 继续工作」恢复。要看完整桌面，点 Mac 菜单栏的 Zephpane 图标切到整屏，再选主屏或副屏。[查看双屏演示 ↗](https://zephpane.ditch-raga-4j.workers.dev/zh-hans/#displays)

## 安装与自建

- **安装包**　v0.1.0 的 Mac 应用使用开发签名，尚未公证。Windows 安装程序未签名。运行前请核对 [SHA-256](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/SHA256SUMS)。[发行说明](https://github.com/PeterWind6174/Zephpane/releases/tag/v0.1.0)中也提供 Mac ZIP、Windows 便携版和卸载工具。
- **跨网络连接**　可以自建账号、信令和中继服务。下载 [Linux x64 服务端](https://github.com/PeterWind6174/Zephpane/releases/download/v0.1.0/zephpane-server-0.1.0-x86_64-unknown-linux-musl.tar.gz)，按[部署指南](server/deploy/README.md)选择 Docker Compose 或 systemd。
- **使用帮助**　[支持的平台与连接方向](https://zephpane.ditch-raga-4j.workers.dev/zh-hans/compatibility/) · [v0.1.0 详细用法与快捷键](https://github.com/PeterWind6174/Zephpane/blob/v0.1.0/README.md) · [反馈问题](https://github.com/PeterWind6174/Zephpane/issues)

## 开发与许可

Zephpane 正在逐步实现 macOS、Windows 和 Linux 之间的双向控制。当前版本支持 Mac 控制 Windows 11，下一步是从 Windows 控制 Mac。[开发路线](docs/04-master-plan.md)

[构建与运行](BUILD.md) · [平台端点](endpoints/) · [会话核心](session-core/) · [服务端](server/) · [跨端测试](tests/e2e/README.md) · [官网源码](website/README.md) · [文档索引](docs/README.md)

服务端、部署文件和项目文档采用 Apache-2.0。平台端点和会话核心采用 PolyForm Noncommercial 1.0.0，商业授权可通过 [GitHub Issues](https://github.com/PeterWind6174/Zephpane/issues) 联系维护者。详见[许可说明](LICENSE)和[第三方声明](THIRD_PARTY.md)。
