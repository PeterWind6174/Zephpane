# Zephpane 官网

[访问官网](https://zephpane.ditch-raga-4j.workers.dev/) · [窗口融合演示](https://zephpane.ditch-raga-4j.workers.dev/zh-hans/#fusion) · [部署记录](../docs/34-website-plan.md#公开站点与发布验收)

推送到 `main` 的改动涉及 `website/` 时，Cloudflare Workers Builds 会自动构建并发布官网。仅修改仓库根目录的 README 或 `docs/` 时，官网保持当前版本。

## 本地预览

从仓库根目录执行下列命令。构建使用 Node.js 自带模块，不需要安装前端框架。

```sh
node website/build.mjs
python3 -m http.server 4173 --bind 127.0.0.1 --directory build/website
```

打开[简中首页](http://127.0.0.1:4173/zh-hans/)。修改源文件后重新运行第一条命令并刷新。站点依赖根路径，不能从文件系统直接打开。构建只将 `public/` 和生成的页面写入 `build/website/`。生产构建须先用 `SITE_URL` 提供正式站点根网址，用于 canonical、语言链接、分享卡片及站点地图。当前默认值为本机地址。

## 目录与内容

- [构建入口](build.mjs)生成简中、繁中和英文各五页，根页面与简中首页一致。导航、页脚、主题和元信息在这里维护。
- [首页](src/home.mjs)用同一份笔记串联整屏、融合、文档和文件操作。[子页](src/info.mjs)维护指南、兼容性、获取方式和隐私说明。[公共界面](src/ui.mjs)维护外链、平台矩阵和图标。目前支持 Mac 控制 Windows 11。下载页指向 [v0.1.0](https://github.com/PeterWind6174/Zephpane/releases/tag/v0.1.0) 的 Mac DMG、Windows 安装向导和 Linux 自建服务包。发布新版时同步更新 `src/ui.mjs` 的版本与文件名，再核对三语下载弹窗及 SHA-256 清单。
- [繁中词条](src/zh-hant.json)从简中初转后调整平台术语。文字变化时同步维护译文与字体覆盖。三端的界面截图保留简中原型。
- [首屏](public/lens.js)把原型壁纸栅格化为一张 GPU 纹理，以距离场合成丝带、两颗液滴和远程桌面。在首屏之外暂停，窗口展开后静止时停止绘制。无 WebGL 2、减少动态效果、纹理不可用或脚本禁用时提供文档流内的静态画面。
- [交互](public/site.js)管理语言、主题、演示、兼容性和系统弹窗。均使用示例数据。构建产物不连接客户端、账号、信令或中继服务。
- 样式分为 [全站](public/base.css)、[首屏和桌面](public/home.css)、[演示和窄屏](public/demos.css)。设计依据、文案和验收记录见[官网计划](../docs/34-website-plan.md)。

## 浏览器回归

测试需要另备 Playwright 及对应浏览器。可用 `PW_MODULE` 指向本机已安装的 playwright 模块目录，`PREVIEW_URL` 指向另一个本地预览地址。Edge 使用本机安装的 msedge，Chromium 可用 `chromium` 参数。启动预览后在仓库根目录运行。

```sh
node website/tests/smoke.mjs edge
node website/tests/smoke.mjs webkit
node website/tests/smoke.mjs firefox
```

测试检查三个平台的三语下载链接、校验清单、窄屏弹窗、首屏和倒滚、六组视口、键盘和主题、演示状态、文件拖放、九种连接方向、弹窗焦点和三语页面。还会模拟纹理加载失败、禁用 WebGL 和关闭页面脚本。测试用独立浏览器，不会控制本机应用或远程电脑。首屏动态检查需要运行环境支持 WebGL 2。

## 素材与许可

- [窗口融合示意图](public/media/fusion.jpg)供 GitHub README 和三语网页分享卡片共用。取自官网的融合演示，搭配[原型](../prototype/Zephpane.html)的蓝色壁纸和 Dock，在 1200 × 630 的视口中排列窗口，以 1.5 倍像素密度截图。
- [品牌图标](../endpoints/ui/marks/Ribbon.svg)来自本项目 `2e43b47` 的 endpoints 模块，沿用 [PolyForm Noncommercial 1.0.0](../LICENSES/PolyForm-Noncommercial-1.0.0.txt)。项目其他原创内容见[仓库许可](../LICENSE)。
- 三张设备页为 2026-12-27 工作区[原型](../prototype/Zephpane.html)场景 `#mac`、`#win`、`#linux` 的 2 倍截图，移除了原型导航、用户信息和网络地址，导出为 WebP。壁纸来自 `wallpaper('blue')`，示例应用图标来自 `appIcon`。该原型快照的 SHA-256 为 `3f621a7bf21e2f26477de339666cb6a24805a8059bceccda74bce0cfcd50c1d5`。
- 标题字体为本地 WOFF2 字符子集，来自 [Noto Serif SC 2.003](https://github.com/google/fonts/tree/main/ofl/notoserifsc) 和 [Fraunces 1.000](https://github.com/google/fonts/tree/main/ofl/fraunces)，均按 SIL OFL 1.1 分发。保留 [Noto 许可](public/fonts/NotoSerifSC-OFL.txt) 和 [Fraunces 许可](public/fonts/Fraunces-OFL.txt)。原始可变字体的 SHA-256 分别为 `050080d9255a86808f2945bffac582b31ef32bc36411ce29563b4961670c66f9` 和 `177ff6c0f14e5550a3c624247cd1189611d4eb65d000b14944c63d967958abbb`。
- 参考站点的网页、脚本和对照截图只用于本地调研。网站代码、着色器和演示由本项目独立实现，浏览器无需请求参考站。
