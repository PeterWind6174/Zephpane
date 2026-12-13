# 第一阶段构建与运行

本版使用已登录、已解锁的 Windows 11 x64 主机和 Apple Silicon Mac 控制端。两端用 `--version` 输出相同的源文件内容编号。最新试用包、实测范围、回退办法见[试用交付](tests/e2e/2026-12-13-handoff.md)，连接步骤见[最小人工清单](tests/e2e/2026-12-13-acceptance.md)。

## Mac

已验证 Qt 6.11.1 arm64、Xcode 27.2、CMake 4.5、Ninja 1.13.2、Rust 1.100.0。CMake preset 从 `~/Qt/6.11.1/macos` 加载 Qt。用其他安装位置时，在配置命令中指定 `-DCMAKE_PREFIX_PATH=/实际/kit`，打包脚本使用 `QT_KIT`。用于准备依赖的 Python 需要 3.11 或更新。

在仓库根目录执行。若已有相应工具链，可直接使用。以下安装命令将 Rust 放在仓库的 build/tools 下，变量只在当前终端有效。

```sh
mkdir -p build/tools
export CARGO_HOME="$PWD/build/tools/cargo" RUSTUP_HOME="$PWD/build/tools/rustup"
export PATH="$CARGO_HOME/bin:$PATH"
curl -fLsS https://sh.rustup.rs -o build/tools/rustup-init.sh
sh build/tools/rustup-init.sh -y --no-modify-path --profile minimal --default-toolchain 1.100.0
python3 scripts/prepare-webrtc.py mac-arm64 build/tools/webrtc
cargo fetch --locked
scripts/build-mac.sh
scripts/package-mac.sh
```

Mac 构建脚本运行 Cargo 测试、CMake 和 CTest。两个测试代理会短暂显示测试窗口并退出，套接字测试需要系统允许本地 TCP/UDP。打包脚本收集 QML import scanner 选中的模块，签署代理、Qt 插件、framework 和应用本身，然后实际启动 Cocoa 界面。输出在 `dist/<构建号>/mac/`。还可用 `cargo fmt --all --check`、`cargo clippy --locked --offline --all-targets -- -D warnings` 和 Qt kit 的 `qmllint --max-warnings 0 endpoints/ui/Main.qml` 复核格式与静态检查。Rustfmt/Clippy 可用同一项目内的 rustup component add 安装。

## Windows

需要 MSVC v143（14.44）、Windows 10/11 SDK（验证版 10.0.26100.0），以及 Visual Studio C++ 工具附带的 Ninja 与 CMake。已在 Visual Studio Community 18 下调用已安装的 v143 工具集。Windows 主机使用系统原生界面和 WGC。

以下命令在仓库根目录的 PowerShell 执行。准备脚本以 SHA-256 校验发行归档，Rust 和 WebRTC 写入 `%USERPROFILE%\ZephpanePhase1\tools\offline`。构建脚本用 setlocal 设置 PATH 并选择静态 MSVC 运行库。

```powershell
.\scripts\prepare-win.ps1
$env:CARGO_HOME="$env:USERPROFILE\ZephpanePhase1\tools\cargo-cache"
& "$env:USERPROFILE\ZephpanePhase1\tools\offline\rust\bin\cargo.exe" fetch --locked
.\scripts\build-win.cmd
.\scripts\package-win.ps1
```

已准备好依赖的测试机可直接从 `build-win.cmd` 开始。用新目录复测可在构建前设置 `$env:ZP_BUILD_DIR='build/accept-win'`，再运行 `.\scripts\package-win.ps1 -BuildDir build/accept-win`。开箱运行目录在 `%USERPROFILE%\ZephpanePhase1\releases\<构建号>`，旁边有 ZIP。

构建脚本在两端都执行离线锁定构建。测试机无法访问依赖源时，在联网的工作副本执行 `cargo vendor --locked --versioned-dirs vendor`，将其标准输出中的源替换配置保存到**独立测试副本**的 `.cargo/config.toml`，把 vendor 目录一起复制到该副本根目录。无需修改用户级 Cargo 配置。更新根目录锁文件时从相同的 vendor 目录执行 `python3 scripts/cargo-notices.py vendor` 并复核，带 `--check` 可验证已提交的清单。

## 双机传输、授权与停止

Mac 选择「由 Windows 发起」，确认地址为本机局域网 IPv4 和端口，点「等待连接」。在 Windows 登录桌面双击 ZephpaneHost.exe，选「连接到 Mac」，输入 Mac 显示的地址。也可用 Start-Host.cmd 输入 IPv4 走默认端口。两端核对两组代码，Mac 确认后在 Windows 分项授权。首次建议只用前四项。默认进入主屏。在 Windows 主屏的面板结束共享，或者 Mac 点「断开」。控制台模式也可按英文 Q。启用持久信任需双方选择，额外权限仍须按会话批准。

局域网模式独立运行。初始信令默认 TCP 48730。Windows 也可选「等待 Mac 连接」或运行 `ZephpaneHost.exe <Windows局域网IP>:48730 blacklist.txt`。Mac 选择「由 Mac 发起」并输入 Windows 地址，这时 Windows 需要允许对应入站信令。两端共享单个原生 WebRTC PeerConnection。视频使用 VP8，条件合适时可协商 Windows 硬件 H.264 编码和 Mac 硬件解码。控制与数据经 DTLS/SCTP 传送，查看实际 ICE 选中路径。另选自建模式需要独立实例、验证过的服务地址和公钥，见[部署说明](server/deploy/README.md)与[选路复测](tests/e2e/2026-12-13-trials.md)。

应用列表和黑名单在主机裁决。UTF-8 的 blacklist.txt 每行填写一个应用 ID 或可执行文件名，行首 # 表示注释。可用 `ZephpaneHost.exe --apps` 查看本机目录，`--displays` 查看当前桌面显示器，`--probe` 打印样本应用和目录计数。图形主机默认状态目录为 `%LOCALAPPDATA%\Zephpane\Host`。控制台测试用单独的规则目录，设备标识位于规则文件旁的 device-id.txt。Mac 代理按设备标识与应用标识生成独立 bundle ID，代理通过父进程管道共享会话。模式切换、撤权和断开回收视频绑定，窗口关闭请求单独发送到目标应用。

## 自动化联测入口

两端先完成各自的构建。先启动 Mac 命令，再从 Windows **当前用户桌面**运行对应命令。替换 `<Mac-IP>`。测试进程自行退出，窗口采集测试只创建和捕获专用色块窗口。

| 验证 | Mac | Windows |
| --- | --- | --- |
| VP8、双向回执、同一窗口遮挡后变色 | `build/mac/peer_test listen@<Mac-IP>:48736 viewer --wgc` | `build\win\peer_test.exe dial@<Mac-IP>:48736 host --wgc` |
| 1、3、9 窗负载及资源回收 | `build/mac/load_test listen@<Mac-IP>:48737 viewer` | `build\win\load_test.exe dial@<Mac-IP>:48737 host` |

构建工具包固定版本、来源与通知文件见[第三方说明](THIRD_PARTY.md)。正式账号、授权续期和中继在第二阶段接入。变更传输时须保留源实例、授权代际、几何版本、操作回执、视频轨失效和独立代理所有权，并重跑上述测试及 T01–T13。

另有两项需要同一局域网两端配合的 QtTest。第一项在 Mac 运行 `QT_QPA_PLATFORM=offscreen ZP_TEST_VIEWER_ADDRESS=listen@<Mac-IP>:48738 build/mac/viewer_test liveWindowsCapture`，再在 Windows 交互桌面运行 `build\win\peer_test.exe dial@<Mac-IP>:48738 host --viewer-fixture`。第二项在 Mac 运行 `QT_QPA_PLATFORM=offscreen ZP_TEST_DENIAL_ADDRESS=listen@<Mac-IP>:48739 build/mac/viewer_test liveConsentDenial`，在 Windows 运行 `.\tests\e2e\deny-local.ps1 -HostExe <已解压的ZephpaneHost.exe完整路径> -MacAddress <Mac-IP>:48739`。将占位符连同尖括号替换为实际值。后者只拒绝测试进程自己的授权对话框。实测结果见[双机验证记录](tests/e2e/RESULTS.md)。

离线写回测试可用 `QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software build/mac/viewer_test scopedWriteback transferCenter`。仅当已同意专用样本写回时才单独运行 `liveWriteback`。先生成一次性 32 位小写十六进制标记。在全新的 Windows 测试状态目录中放置空的 blacklist.txt，子目录 Exchange 仅有 Sample.txt。文件用 ASCII 写入 `Zephpane exchange <标记>` 和一个 LF，不含尖括号和 BOM。Mac 设置 `ZP_TEST_WRITE_ADDRESS=listen@<Mac-IP>:48732` 和 `ZP_TEST_WRITEBACK=<标记>` 再运行 `viewer_test liveWriteback`，Windows 用 `ZephpaneHost.exe dial@<Mac-IP>:48732 <专用状态目录>\blacklist.txt` 连接。核对两端代码，勾选整屏桌面、发送文件、接收文件和允许写回，取消其余项。请勿选择其他目录。看到 `await revocation` 后从 Windows 点「停止数据共享」，不要直接断开。确认两端返回 0，并核对原件备份、第一份修改和冲突副本。测试仅在权限、范围和样本均匹配后才写回。详见[现场复测](tests/e2e/2026-12-13-computer-use.md)。

### 打包版 MCP 会话复核

在两端使用专门的测试工作区。Windows 仅对计算器开放查询，对 [uia_test 两个合成窗口](tests/e2e/uia/README.md)开放查询和截图。核对本次连接后从 Mac 的 Agent 中心建立无操作权、可申请截图的临时客户端。用界面配置中的 command 和 args 的第二项分别替换下方可执行文件和配置路径。不要打印或复制票据正文。

```sh
python3 -B tests/e2e/check_agent_session.py "$VIEWER" "$CONFIG_PATH" read
python3 -B tests/e2e/check_agent_session.py "$VIEWER" "$CONFIG_PATH" fixtures
```

read 需要可见的计算器，fixtures 还需同时运行 --fixture 和 --fixture-clear。在整屏、后台、融合分别执行。点「显示画面并接管」后用 paused 代替 read。恢复后撤权，用 revoked 验证原配置不可再用。融合中另建一份只选计算器、无截图无操作的配置，用新路径运行 limited，切回整屏后检查 revoked。只读测试不会自行改动授权，结束后恢复 Windows 应用范围。
