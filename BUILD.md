# 第一阶段构建与运行

使用已登录、已解锁的 Windows 11 x64 主机和 Apple Silicon Mac 控制端。交付联测用 `--version` 核对双端同版。单独检查 Mac 换版授权可连接协议兼容的现有 Windows 主机，记录两端各自的构建号。

## 开发版与试用版

- 第六轮开发版中，两端和服务端均支持**个人设备**时，用同一账号登录，在 Windows 打开「允许本机被控」，从 Mac「我的设备」连接。Windows 仍核验设备身份和授权。旧授权保留原范围，仅观看不能控制，Agent 独立授权，默认关闭。
- 用开发版做**附近配对**时，从 Mac 选择附近的 Windows，在 Mac 输入 Windows 显示的六位码，或在 Windows 点「允许」。默认记住这台 Mac，临时使用可取消勾选。启用每次本机确认后须在 Windows 同意。帮他人时使用「临时协助」，按次授权。实现与验证范围见[第六轮记录](docs/20-round6-execution.md)。
- **当前试用入口**见[仓库首页](README.md#试用版与回退)。双端仅保留第一版 `phase1-2f233acc94d1`，同时作为下轮开发的恢复基线。后续按[稳定版保留规则](docs/10-computer-use.md#稳定版保留规则)选择回退包。下文长码核对和限期授权适用于早期版本及兼容入口。

### Mac 固定开发应用与回退

日常联测只打开 `~/Applications/Zephpane.app`。按[固定应用与授权流程](docs/10-computer-use.md)先核对现版，再从仓库根目录准备候选。平常增量编译和离屏检查用下文的 L0 入口，准备在机器上换版时才归档。

```sh
python3 scripts/develop-mac.py status
python3 scripts/develop-mac.py prepare
candidate=$(cat build/round5-mac/build-id.txt)
python3 scripts/develop-mac.py status
printf '候选构建 %s\n' "$candidate"
```

准备成功后核对候选和当前版均有归档。保存工作、断开会话并按 `⌘Q` 退出后，在同一个终端执行换版。

```sh
python3 scripts/develop-mac.py switch "$candidate"
python3 scripts/develop-mac.py status
```

`switch` 只替换应用。随后从固定路径重新打开，重新取得 Computer Use 对象。回退时将 `"$candidate"` 换成先前记录的旧构建号。脚本先校验 ZIP 的 SHA-256、嵌套代码签名、固定证书和版本，再原子交换新旧应用。正在运行、当前版没有归档或验签失败时会停止。安装后复核失败会换回原包。回退仅涉及 Mac 应用，不会还原账号、偏好或 Windows 主机。涉及协议变化时另用同版 Windows 包。

本机专用的 `rollback/` 不入 Git，清理构建缓存时保留。每个构建目录存放已签名的完整 ZIP 和 `SHA256SUMS`。根目录的 `identity` 保存 Apple Development 证书指纹，私钥留在钥匙串。`agents.json` 记录每个设备和应用组合的摘要、显示名与是否使用辅助窗口。局域网配对和自建服务可能对应不同标识。换设备、换证书、新增应用或更换信任身份时可能需另行授权。发布包不携带这份本机清单。

### 双端出包

确认双端增量构建目录里的 `build-id.txt` 一致。下列命令在全新的发布目录中生成应用和安装包，不会替换既有目录。

- Mac 在当前终端将 `ZP_CODESIGN_IDENTITY` 设为钥匙串中所选代码签名证书的指纹，再运行 `ZP_PACKAGE_DMG=1 scripts/package-mac.sh build/round5-mac`。脚本从内部组件向外签名，验证嵌套助手并只读挂载镜像。未指定签名身份时仅做本机临时签名。Apple Development 试用包未公证。
- Windows 在项目根目录运行 `pwsh.exe -NoProfile -File .\scripts\package-win.ps1 -BuildDir build/round5-win -ReleaseRoot <独立输出目录> -WithService`。发布时使用 PowerShell 7。测试机上的 Windows PowerShell 5.1 会把 ZIP 内的子目录分隔符写成反斜杠，无法通过 Mac 跨平台验包。将 `ZephpaneSetup-<构建号>.exe`、`ZephpaneUninstall-<构建号>.exe` 和 `Zephpane-<构建号>-win-x64.zip` 放到 Mac 同一构建号目录的 `windows/` 下。带服务的中间 ZIP 由 .NET Framework 4.8 的 csc 编入 EXE。安装版与便携版使用相同的 Host 与 Qt 运行时。安装版增加服务、开始菜单和仅本应用在 Private、Public 本地子网的入站规则，完成页默认不勾选接入。安装和卸载不调整系统 PATH、网络类别或 UAC 策略。
- 在 Mac 运行 `python3 -B tests/e2e/check_packages.py dist/<构建号> --inspect-release` 核对 Mac 归档、便携版和 EXE 内嵌服务包的组件、运行库和版本。Windows 上可在管理员终端用 `ZephpaneSetup-<构建号>.exe --verify` 检查向导页面初始化、默认接入选择和内嵌安装材料，不启动服务。独立卸载程序只嵌入管理脚本，运行 `ZephpaneUninstall-<构建号>.exe --verify` 自检页面及脚本校验，不执行卸载。两份 EXE 均须返回 0。自建服务见 [Linux 部署指南](server/deploy/README.md)。

本轮成品目录附 `SHA256SUMS`。拷贝后，在该目录运行 `shasum -a 256 -c SHA256SUMS`，清单内每一项都应显示 `OK`。确认来源时还应核对签名。Windows 试用机的安装目录为 `C:\Program Files\Zephpane`，可在 PowerShell 用 `& "$env:ProgramFiles\Zephpane\Manage-ZephpaneService.ps1" -Action Status` 查看版本和运行状态。工作台 `Ready` 时仍需在 Windows 上确认「允许本机被控」已开启。

### 封包与私有更新

将上面的双端成品放在同一 `dist/phase1-…/` 下。另将 [自建服务](server/deploy/README.md) 的两个分发包（Mac arm64、Linux x64）和相同版本的 `server/deploy/README.md` 放入该目录的 `server/`。在 Mac 端使用装有 Python 3 和 `cryptography` 的构建环境。

```sh
build_id=$(cat build/round5-mac/build-id.txt)
python3 -B scripts/publish-release.py seal "dist/$build_id"
(cd "dist/$build_id" && shasum -a 256 -c SHA256SUMS)
python3 -B scripts/publish-release.py stage "dist/$build_id" build/releases --notes "本次更新的简短说明"
```

`seal` 复查版本、组件、嵌套签名和服务包，再为八个分发文件生成清单。重复执行时只校验，不覆盖不同的清单。禁止把固定应用的本机代理一起分发。桌面发行包使用同一个 Mac 签名身份，安装时会再次核对。开发机上的固定应用使用上面的 `develop-mac.py` 单独切版。

更新首页和试用指南的下载链接后，运行 `python3 -B scripts/publish-release.py links "dist/$build_id"`。它只读检查两份指南，确认客户端、服务端及校验文件属于本次交付，回退目录仍可访问。

`stage` 只生成本地私有通道。签名密钥由发行负责人离线保管，默认读 `rollback/release-signing.pem`。更换电脑可用 `--key <文件>` 指定同一密钥，参数放在 `stage` 前。丢失密钥时停止发布，勿擅自重建信任。Apple 签名证书、实例身份密钥和更新清单签名密钥各自独立。服务器只接收 `stable.json` 和它指向的 `<构建号>/mac`、`<构建号>/windows`，发布与查询见[服务部署说明](server/deploy/README.md)。清单有效期 90 天，可对完全相同的包续签。

## 按改动快测（L0）

只改访达与融合窗口拖放时，Mac 可运行 `build/round5-mac/ZephpaneFixtureAgent --file-drag-check`。它加载 AppKit，但禁止激活应用，只使用独立粘贴板和未显示的窗口。它能检查落点提示、拖出与取消，无法代替访达和资源管理器之间的一次真实拖放。协议和落盘逻辑另用 `ctest --test-dir build/round5-mac -R '^viewer_transfer_isolated$' --output-on-failure`。

在仓库根目录复用已配置的 Ninja 构建目录。首次准备工具和依赖见下方平台章节。脚本优先使用 `--build-dir`，其次是 `ZP_BUILD_DIR`，再查找有 CMake 缓存的 `build/round5-mac` 或 `build/round5-win`，最后使用对应的 `build/mac` 或 `build/win`。

```sh
python3 -B scripts/check-change.py --list
python3 -B scripts/check-change.py --dry-run lock writeback menu shortcuts
python3 -B scripts/check-change.py pacing
python3 -B scripts/check-change.py latency
python3 -B scripts/check-change.py navigation --case deviceHome
python3 -B scripts/check-change.py clipboard
python3 -B scripts/check-change.py lock writeback menu shortcuts
python3 -B scripts/check-change.py --case localStartMenu --case shortcutStaleJobs
```

日用功能可按改动单选 `updates`（版本、安装确认）、`workspace`（设备与工作区）、`roaming`（睡眠与恢复）、`picture`（画质与帧调度）、`documents`（文件选择与文档传输）。例如只改了更新弹窗，运行 `python3 -B scripts/check-change.py updates`。多组选项会合并相同目标和用例。用 `--dry-run` 查看命令，不会启动实际安装器或新服务。

Windows 用已加载 MSVC x64、CMake 和 Ninja 的开发者终端，沿用 `ZP_TEST_ROOT` 和 `ZP_QT_KIT`。可在任一端预览另一端的命令。

```powershell
python -B scripts/check-change.py --platform win --dry-run menu pairing
python -B scripts/check-change.py --build-dir build/round5-win menu
python -B scripts/check-change.py navigation clipboard
```

`--list` 列出本平台的功能组、目标和可单选的 QtTest 函数。`startup` 检查 Mac 的独立自检配置，或 Windows 的安装版首次待命。Mac 开发包可执行 `Zephpane.app/Contents/MacOS/Zephpane --smoke`，会在临时目录读写偏好，跳过自动登录、附近发现和 Finder 事件，使用离屏渲染后自行退出。只选本次改动涉及的组。例如 Mac 的 `placement` 检查切回融合后的窗口位置，`lock` 检查桌面中断后的原设备重连，`pacing` 只构建并运行 `frame_pacing_test`，`menu` 在 Mac 选 `localStartMenu`，在 Windows 选 `startMenuRanks`。不指定组或用例时脚本会提示用法并退出。

脚本一次增量构建所选目标及其 CMake 依赖，每个独立测试运行一次，QtTest 函数去重后合并到一个 `viewer_test` 或 `win_workspace_test` 进程。测试进程限时 60 秒，失败即停。请通过脚本执行，子进程会清除真机测试变量，使用离屏 Qt、软件渲染和内存剪贴板。用例只用本机数据或回环连接，不发起局域网发现。

部分 Windows 环境下，Ninja 无法识别本地化的 MSVC `/showIncludes` 前缀。CMake 会按项目内的直接和间接引用确定部分测试与媒体头文件的重编译范围。遇到无法解析的项目引用时，仍按原模块范围重编译。

选 `navigation` 验证设备页、配对选项、导航和主题。选 `display` 验证屏幕与融合坐标。选 `clipboard` 时，Mac 在内存中验证图片和访达准备流程，Windows 检查 DIB 格式。要看实际命令，加 `--dry-run` 即可。

选 `latency` 在两个内存端点间用项目锁定的 dcSCTP 库比较默认和直连重传策略。虚拟时钟每 300 ms 发一条有序消息，检查连续丢包后的最大交付间隔、消息顺序、旧接收端兼容性与无损时的多余重传。Mac 还会检查遮挡时的控制心跳、暂停恢复和画质提示。结果不代表实际网络延迟。升级 WebRTC 时须重新检查 `DirectTransportFactory` 使用的版本相关接口，并用 `ZP_TRACE=1 build/round5-mac/peer_test` 确认两端都加载了直连配置。

按[第 22 号计划](docs/22-codex-resume-plan.md)执行时，同一批改动只做相关的 **L1** 双机短测，增量构建受影响的目标。**L2** 留到阶段冻结，核对签名、版本和实际安装状态，整轮仅安排一次真人走查。历史耐久性用例仍保留在文末，未纳入本轮交付验证。

## Windows 安装服务的独立验证

在 64 位 Windows PowerShell 或 pwsh 下运行以下离线检查。它们使用合成目录和模拟的服务状态，不需管理员权限，不安装服务。

```powershell
.\tests\e2e\check-service-setup.ps1
.\tests\e2e\check-service-listing.ps1
.\tests\e2e\check-service-start.ps1
.\tests\e2e\check-service-cleanup.ps1
```

### 安装入口

用 `scripts\package-service.ps1` 指定 `-BuildDir`、同版 Qt 运行库所在的 `-Runtime` 和新的 `-OutputDirectory`。在可信的构建机上独立保存输出的 `BuildId`、`ManifestHash`、`SetupHash` 和 `LauncherHash`。只用本机固定磁盘上的完整目录。打开安装包前，先用 `Get-FileHash` 将 `Setup-ZephpaneService.ps1` 和 `Install-ZephpaneService.cmd` 的 SHA-256 与独立记录的后两项分别核对。不要只依赖下载目录里的清单。

在已核对的包目录运行 `.\Setup-ZephpaneService.ps1` 仅校验管理脚本、卸载入口、清单和所有载荷，核对输出的构建号和清单摘要。也可用可信管理脚本的 `-Action Verify -Bundle $bundle -ManifestHash $digest` 独立检查清单及载荷。两个入口都不会启动主程序或注册服务。

正式安装前从托盘退出便携版，用已登录的本人管理员账号双击包内 `Install-ZephpaneService.cmd`，按 Windows 提示确认。该入口安装自动启动的 Zephpane 服务。请在任务栏托盘打开应用，核对「允许本机被控」和受信任的设备。受执行策略限制时请停止并检查来源，不要降低安全策略。新版全新安装会登记到 Windows「设置 → 应用 → 已安装的应用」，可选择 Zephpane 并点击「卸载」，也可双击安装目录 `%ProgramFiles%\Zephpane\Uninstall-ZephpaneService.cmd`。这两种入口都要求原安装账号确认。更新已有安装请用管理脚本的 `Upgrade`。下面的隔离试验不能双击正式安装入口。

开发机使用[安装版回退流程](docs/25-release-tryout.md#回退)，先核对 `Previous`。历史脚本 [Return-to-09244c.cmd](scripts/Return-to-09244c.cmd) 依赖已清理的旧便携包，当前环境不要使用。

### 独立测试实例

以下命令在本机管理员终端运行，`$bundle` 和 `$digest` 分别为包目录和独立保存的 `ManifestHash`。如需同时验证新安装入口，可用 `& "$bundle\Setup-ZephpaneService.ps1" -Install -TestInstance -NoStart` 代替下面的 Install 命令。两种安装命令只用其一。

```powershell
$manage = '.\scripts\Manage-ZephpaneService.ps1'
& $manage -Action Install -TestInstance -NoStart -Bundle $bundle -ManifestHash $digest
& $manage -Action Start -TestInstance
& $manage -Action Status -TestInstance
& $manage -Action Stop -TestInstance
```

`-TestInstance` 只使用手动启动的 `ZephpaneTest` 和独立临时配置，不与日常主机并用。新装实例在已安装的应用中显示为 `Zephpane (validation)`。用 `Status` 的 `AppEntry` 检查卸载项是否存在。升级和回退会同步更新此项的版本和图标。旧版未登记卸载项的安装继续使用原卸载入口。托管工作台主动退出后，服务仍可显示 Running。用安装账号在本机管理员终端再次运行 `-Action Start`，只重新启动当前已解锁的工作台。已经在运行时不打断连接，不在锁屏期间保存启动请求。状态中的 Ready 表示工作台已初始化。Exited 表示已退出，Recovery 表示等待首次恢复，RecoveryLimit 表示本次登录的自动恢复次数已用完，Retry 和 StartFailed 分别表示正在重试和启动重试用尽。旧版服务不支持同次登录重开，须先升级或在确认没有连接后停止再启动。

新包用 `Upgrade` 代替 `Install`，带上新目录和校验值。用 `Rollback` 在当前和上一版间切换。所有操作都要保留 `-TestInstance`。若之前用旧版脚本安装，请使用新包中可信的脚本维护。

```powershell
& $manage -Action Cleanup -TestInstance
# 核对 Superseded 和 LogicalBytes 后才执行下一行
& $manage -Action Cleanup -TestInstance -Apply
& $manage -Action Uninstall -TestInstance
```

清理只处理受保护的安装目录中已登记且不再用于回退的版本。占用导致中断时，解除占用后重试相同命令。遇未知文件、链接或内容不一致时，先核实原因。卸载也可从安装目录打开 `Uninstall-ZephpaneService.cmd`，按 Windows 提示操作。试验期间配置的临时防火墙规则需按原名称另外移除。服务只托管登录用户的普通桌面，不能解锁或操作 UAC。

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

Mac 构建脚本运行 Cargo 测试、CMake 和 CTest。完整测试会短暂显示测试窗口并退出，套接字测试需要系统允许本地 TCP/UDP。运行包含 `discovery` 的测试前，请先断开会话并按 ⌘Q 退出其他 Zephpane。设备页即使显示「未连接」也会独占 UDP 48733 来发现已配对的主机。可用 `lsof -nP -iUDP:48733` 查看占用者。打包脚本收集 QML import scanner 选中的模块，签署代理、Qt 插件、framework 和应用本身，再用 Qt offscreen 平台加载打包的工作区。输出在 `dist/<构建号>/mac/`。还可用 `cargo fmt --all --check`、`cargo clippy --locked --offline --all-targets -- -D warnings` 和 Qt kit 的 `qmllint --max-warnings 0 endpoints/ui/*.qml` 复核格式与静态检查。Rustfmt/Clippy 可用同一项目内的 rustup component add 安装。

## Windows

需要 MSVC v143（14.44）、Windows 10/11 SDK（验证版 10.0.26100.0），以及 Visual Studio C++ 工具附带的 Ninja 与 CMake。已在 Visual Studio Community 18 下调用已安装的 v143 工具集。Windows 工作区动态链接 Qt 6.11.1 MSVC x64，主机沿用 WGC、Windows 本地授权和常驻共享控件。

默认构建使用 `%USERPROFILE%\ZephpanePhase1\tools\Qt\6.11.1\msvc2022_64` 或 `ZP_QT_KIT`。需要官方 Qt Base、Qt Declarative、Qt SVG 三个组件，解压到同一前缀。独立解压时在 `bin/qt.conf` 中填写 `[Paths]` 和下一行 `Prefix=..`。Qt kit 的 `Licenses` 目录指向 `%USERPROFILE%\ZephpanePhase1\tools\Qt\Licenses` 或 `ZP_QT_LICENSES`。打包还使用 VS 提供的 Microsoft.VC143.CRT 14.44.35112 x64 运行库，可用 `ZP_VC_RUNTIME` 指定相应目录。依赖归档来自[官方目录](https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6111/qt6_6111_msvc2022_64/qt.qt6.6111.win64_msvc2022_64/)，完整文件名由 `6.11.1-0-202605090529`、组件名和 `-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z` 连成。

| 组件 | SHA-256 |
| --- | --- |
| qtbase | `7f97edc3937fec7383eb865e010ed5128155bf9c80a563abca450860f3e9bef5` |
| qtdeclarative | `fc716b905581922ee8254740ae0017fcdc90b58138109ce0d9a927c099412f44` |
| qtsvg | `1d75ccf1f1a8fc78612c2c78bc2448f8f68949096d38ff9afe21980e0cb3d9b5` |

以下命令在仓库根目录的 PowerShell 执行。准备脚本以 SHA-256 校验发行归档，Rust 和 WebRTC 写入 `%USERPROFILE%\ZephpanePhase1\tools\offline`。构建脚本用 setlocal 临时设置 PATH，原生主机与 WebRTC 使用静态 MSVC 运行库。Qt 动态依赖仅部署到应用目录。

```powershell
.\scripts\prepare-win.ps1
$env:CARGO_HOME="$env:USERPROFILE\ZephpanePhase1\tools\cargo-cache"
& "$env:USERPROFILE\ZephpanePhase1\tools\offline\rust\bin\cargo.exe" fetch --locked
.\scripts\build-win.cmd
pwsh.exe -NoProfile -File .\scripts\package-win.ps1
```

已准备好依赖的测试机可直接从 `build-win.cmd` 开始。用新目录复测可在构建前设置 `$env:ZP_BUILD_DIR='build/accept-win'`，再运行 `pwsh.exe -NoProfile -File .\scripts\package-win.ps1 -BuildDir build/accept-win`。开箱运行目录在 `%USERPROFILE%\ZephpanePhase1\releases\<构建号>`，旁边有 ZIP。

构建脚本在两端都执行离线锁定构建。测试机无法访问依赖源时，在联网的工作副本执行 `cargo vendor --locked --versioned-dirs vendor`，将其标准输出中的源替换配置保存到**独立测试副本**的 `.cargo/config.toml`，把 vendor 目录一起复制到该副本根目录。无需修改用户级 Cargo 配置。更新根目录锁文件时从相同的 vendor 目录执行 `python3 scripts/cargo-notices.py vendor` 并复核，带 `--check` 可验证已提交的清单。

发布清单 `scripts/qt-windows-6.11.1.sha256` 以 `windeployqt --release --qmldir endpoints/ui --no-compiler-runtime --no-translations --no-patchqt --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler --include-plugins qoffscreen,qsvg,qsvgicon --skip-plugin-types generic,qmltooling,tls,networkinformation` 的输出为基础。用 kit 原文件复核，加入应用本地运行库、路径配置、Qt 许可和软件物料清单。升级依赖时需同步核对和更新清单。打包脚本隔离 Qt 搜索路径，执行 `--workspace-smoke` 和版本核对。应传输完整 ZIP。需要单独回归旧 Win32 工作区时，在独立目录设置 `ZP_LEGACY_WORKSPACE=1` 并重新构建。

## 双机传输、授权与停止

### 从 Mac 发起局域网连接（旧版与兼容入口）

1. 两端打开同一版本。Windows 从「设备」页点「添加 Mac」，或在「允许本机被控」中操作。用默认交换目录，在本机核实地址与端口。主机在现有登录会话中运行。Windows 的登录自启、关闭后留托盘、共享时收起分别设置。开启自启不会提供登录或解锁能力。
2. Mac 在「设备」页打开「连接设备」，已有记录时先点「添加设备」。选「附近设备」和「远程控制」或「仅观看」。需要长期使用时，先打开「在这台 Mac 上记住配对」，再点发现的地址开始配对。也可直接输入 Windows 地址和端口。局域网信令默认 TCP 48730。请仅放行本机所需程序和可信网络。
3. 在两台机器之间核对代码，左段对左段，右段对右段。同一屏幕的左右两段通常不同。对应段有任何一处不同或超时就拒绝。在 Mac 确认后，在 Windows 的应用内授权。只用一次时保持无人值守关闭。需要下次直连时，在 Windows 选择「日常办公」，打开「允许此 Mac 无人值守连接」，选择 7 天、30 天、90 天或长期。打开开关后默认 30 天。
4. 信任有效时，Windows 保持待命，Mac 直接从「我的设备」点「仅观看」或「远程控制」。点名称可查有效期并选连接视图。第一次优先标准融合。支持上次的整屏或标准融合。高清融合将移动 Windows 窗口，需要本次授权。只看请求由主机限制到屏幕和窗口图像。若旧记录没有双端确认的信任，需重新核对身份。
5. 声音、剪贴板、文件收发只有分别勾选记住时才进入保存范围。Agent、端口转发、写回原件、移除文件、跨屏移动等不能由日常办公信任自动取得。临时提升权限不延长旧授权。Windows 可在设备的「权限」中撤销对应授权。只在 Mac 忘记设备不会撤销 Windows 记录。
6. 看到「网络已恢复」后先点选目标窗口再输入。若 Windows 未允许切换前台，有权限时可在「应用」页打开临时桌面，或在「设备」页返回整屏，直接点选目标后再回融合。软件不会补发过期输入。
7. Windows 本机可以暂停或结束，Mac 可断开。为防止远程更改自身的授权，远端不能控制 Windows 端的授权和共享控件。开始共享时默认收起主窗口。需要彻底停用时在 Windows 点「退出 Zephpane」，确认退出。控制台测试版可按英文 Q。

### 其他连接方式

反向连接仍由 Mac 控制 Windows。在 Mac 选择「反向连接」，确认本机地址并点「等待连接」。Windows 在「允许本机被控」打开手动连接，选择「由 Windows 发起」，输入 Mac 显示的地址。双击 `Start-Host.cmd` 与直接打开 `ZephpaneHost.exe` 一样，都会启动图形工作区。请在界面内输入地址。控制台联调可使用 `ZephpaneHost.exe <Windows局域网IP>:48730 blacklist.txt`，它保留独立的旧式单次确认窗口，不能建立无人值守信任。两种入口都要核对身份。

局域网模式独立运行。两端共享一个原生 WebRTC PeerConnection，视频按端点能力协商 H.264 或 VP8，控制与数据经 DTLS/SCTP 传送。以双方实际选中的 ICE 路径为准。自建账号另需独立实例、验证过的服务地址和公钥，见[部署说明](server/deploy/README.md)与[双机结果](tests/e2e/2026-12-15-round3.md#自建服务与公网边界)。测试专用的 SSH 转发、回环 TURN 和一次性凭据仅用于隔离联调。

应用列表和黑名单在主机裁决。UTF-8 的 blacklist.txt 每行填写一个应用 ID 或可执行文件名，行首 # 表示注释。可用 `ZephpaneHost.exe --apps` 查看本机目录，`--displays` 查看当前桌面显示器，`--probe` 打印样本应用和目录计数。图形主机默认状态目录为 `%LOCALAPPDATA%\Zephpane\Host`。控制台测试用单独的规则目录，设备标识位于规则文件旁的 device-id.txt。Mac 代理按设备标识与应用标识生成独立 bundle ID，代理通过父进程管道共享会话。模式切换、撤权和断开回收视频绑定，窗口关闭请求单独发送到目标应用。

## 自动化联测入口

### 可信设备实测

以下用例仅在两台专用测试工作区中运行。测试版 Viewer 使用内存身份和临时偏好，不会替用户启用钥匙串。两端日志可能含短期代码和地址，应放在私有记录目录。测试程序在 Mac 一侧自动确认，操作者必须在 Windows 点允许前查看 Mac 日志中的本次 `PAIR` 行，逐段核对，选择「日常办公」、允许无人值守、7 天，不选数据项。两端不要同时运行其他会话。

在 Windows 交互桌面启动 `desktop_probe.exe 15ac01 --compare`，再从相同工作目录启动 `ZephpaneHost.exe --workspace <新建的专用测试目录>`。两条命令在各自终端分别输出到 probe.log 和 host.log。两端版本相同，构建主机需能找到已部署的 Qt 运行时。在设备首页点「添加 Mac」。本次串可自行换成 6～24 位小写十六进制，不与现有窗口或停止文件重名。确认测试窗口所在主屏能用硬件传输原尺寸图像，再到 Mac 执行下列命令。

```sh
env QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QTEST_FUNCTION_TIMEOUT=760000 \
  ZP_TEST_PAIR_AT='<Windows局域网IP>:48730' ZP_TEST_PAIR_TOKEN=15ac01 \
  ZP_TEST_PAIR_ROUNDS=10 ZP_TEST_PAIR_COMPARE=1 ZP_TEST_PAIR_STALL=1 \
  ZP_TEST_PAIR_PROFILES=balanced,balanced,smooth ZP_TEST_PAIR_SAMPLES=50 \
  ZP_TEST_PAIR_WHEELS=240 build/mac/viewer_test liveTrusted -maxwarnings 30000 -o viewer.log,txt
```

此例先核实十次重连的视图、首帧和五次只看拒绝，再在额外的控制会话中停顿一次测试线程。按单窗、整屏、多窗、整屏的顺序取样。解码尺寸和画布尺寸须一致，同时检查有效轨道数、回执、前台标记和滚轮顺序。结束后在 Windows 的启动目录创建空文件 `stop-15ac01.txt`，等测试窗口按顺序销毁。Windows 本机从设备权限撤销这台测试 Mac，退出测试主机。三份日志齐备后运行下列命令。用例不操作真实文档，失败后不要在同一目录复用已有停止文件的编号。

```sh
python3 -B tests/e2e/check_trusted_live.py viewer.log host.log probe.log
```

只测滚动和画面反馈时，可在全新工作区选择单次连接。保留地址、编号、`ZP_TEST_PAIR_COMPARE=1`、三组画质和取样数。将轮次改为 `ZP_TEST_PAIR_ROUNDS=0`，加 `ZP_TEST_PAIR_ONCE=1`，去掉 `ZP_TEST_PAIR_STALL`。核对双方代码后在 Windows 选择仅本次日常办公。此模式不保存设备，不测无人值守重连。结束测试窗口、退出测试主机后运行下列命令。

```sh
python3 -B tests/e2e/check_trusted_live.py --single-use viewer.log host.log probe.log
```

仅在 Windows 已登录且使用独立试验配置时，可用下面的 L1 命令验证附近配对、记住设备、仅观看和融合。替换 Windows 私网地址，从标准输入提供本次六位码，勿把码写到日志、参数或环境变量里。测试客户端关闭两端的剪贴板自动同步。结束后移除试验配置及其信任记录。

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software ZP_TEST_MEMORY_BOARD=1 \
  ZP_TEST_NEARBY_AT="<Windows-IP>:48730" QTEST_FUNCTION_TIMEOUT=270000 \
  build/round5-mac/viewer_test liveNearby
```

- 可选隐私屏复验。仅在现场明确允许这台 Mac 与独立 Windows 配置配对且有人观察实体屏时，加 `ZP_TEST_QA_PRIVACY=1`，不要同时启用文件或桌面切换测试。首帧后客户端申请开启隐私屏，检查主机回执和断开重连后的关闭状态。另请现场核对遮挡、远端画面及本机 `Ctrl+Alt+P` 退出。回执不能证明显示器已遮挡。
- 可选文件回环。Windows 在本次试验的 `Exchange` 中独占新建 `Zephpane-QA-<串>`，其中的 `ready.bin` 是一次性 32 位小写十六进制随机串的 ASCII 原文，无换行。Mac 增加 `ZP_TEST_QA_FILES=<串>`。测试仅读取标记、新建 inbox、上传并取回 probe.bin。Windows 另行核对 probe.bin 等于标记重复 2048 次后追加十六进制 00 0a ff，再移除本次已核对的两个文件和空目录。目录有链接、其他内容或文件不匹配则停止清理。
- 可选双屏。Windows 将本次 `office_sample.exe` 复制到独立目录，命名为 `ZephpaneSample-<样本>.exe`，在本用户开始菜单创建 `Zephpane Sample <样本>` 快捷方式，参数为 `<样本> --layout-catalog`，工作目录为该独立目录。样本为 6 至 10 位小写十六进制串。需主屏及一个 144 DPI 虚拟扩展屏。Mac 增加 `ZP_TEST_START_MENU=1 ZP_TEST_MENU_SAMPLE=<样本> ZP_TEST_MENU_LAYOUT=1`。仅通过本地菜单处理程序启动该样本，验证首帧、弹窗跟随、还原与副屏另一窗口不变。测试后删除专用快捷方式，在独立目录写入 `stop-<样本>.txt` 并确认样本进程退出。真实 Dock 鼠标操作另验。

L1 单次比较长滚动时，沿用上面的仅本次配置，改为 `ZP_TEST_PAIR_PROFILES=balanced ZP_TEST_PAIR_SAMPLES=10 ZP_TEST_PAIR_WHEELS=240 ZP_TEST_PAIR_TAIL_REPORTS=1`。双端开启 `ZP_TRACE_TIMING=1`，Mac 用 `-o viewer.log,txt > console.log 2>&1` 分开保存用例记录和代理回执。结束后运行以下命令。四段都要有完整的 240 格时间线、原尺寸显示回执和发送计数，还要核实两次窗口激活。命令成功表示证据完整，是否流畅查看 `scroll_summary`。这个结果不参与 L2 的 12 段验收。

```sh
python3 -B tests/e2e/check_trusted_live.py --single-use --burst --sender --activation-log console.log viewer.log host.log probe.log
```

检查发送端排队时，在 Windows 主机进程启用 `ZP_TRACE_TIMING=1`，在上述滚动命令后追加 `--sender`。局域网的十次重连与仅本次授权均可使用，静置、连续前台输入和设备页测试不适用。按输入对应的来源、几何版本与视频轨道分别检查发送计数。首次滚动前后分别报告每个采样区间内累计排队时间增量除以发包增量所得均值的最大值。计数异步返回，不能把一个区间的均值当作某一帧的延迟，也不能将同一区间提交数与编码数之差当作丢帧数。

诊断页按轨道显示“发送前每包平均排队”和“编码目标”。前一项来自相邻报告的 `totalPacketSendDelay` 与 `packetsSent` 增量，单位为毫秒，后一项是编码器报告的 `targetBitrate` 换算的 kbps。两项均可缺省。首个区间、未发送新包或切换线路时不把缺数显示成 0。历史中的 `peakPacketSendMs` 只取同次采样内仍在播放、可见的各轨道区间均值中最大的一项。见 [W3C 出站 RTP 统计定义](https://www.w3.org/TR/webrtc-stats/#dom-rtcoutboundrtpstreamstats-totalpacketsenddelay)。

新版滚动实测日志含这些字段时，`--sender` 还会按轨道和时间顺序交叉核对 Mac 读数与 Windows 发送计数，允许 Windows 日志累计时间取整到微秒、目标码率取整到 kbps。结果中 `sender.viewer` 记录成功配对的样本数与均值峰值。老版本没有这些字段，仍可校验发送端计数，不能将该结果算成双端读数一致。

可先运行 `viewer_test scrollSampleTags` 核对两排互补编号。实机每组的 `wheel-quality` 按最先失败的检查统计尺寸无效、颜色不明确、上下不互补、前缀错误与其他不可读图层，同时记录最长连续不可读数。四个相邻采样点都能读出同一个编号时只加到 `nearby`，不补帧、不替换中心采样、不改变延迟分位数。日志只保留这些计数，不写图像或像素。局域网与中继的检查都要求各组完整且分类合计等于 `unreadable`。旧版整场没有该记录时按旧格式核对。

只观察前台、无需保存设备时，可以在以上单次配置中加 `ZP_TEST_PAIR_OBSERVE_SECONDS=3600 QTEST_FUNCTION_TIMEOUT=4500000`。Windows 使用 `desktop_probe.exe 15ac01 --compare-soak`，会在 190 分钟后自动退出。三份日志用 `check_trusted_live.py --single-use --observe 3600` 核对。仅操作这一个样本，按秒记录 Windows 前台标记与 Mac 图层。外部失焦、暂停或操作版本改变立即停止，不与模拟失焦、模拟停顿、重新选窗混用。用户正在使用桌面时不要启动此测试。

运行中先复制 Mac 的日志，再复制 Windows 主机和测试窗口的日志。执行 `python3 -B tests/e2e/check_trusted_live.py --single-use --observe 3600 --progress VIEWER_LOG HOST_LOG PROBE_LOG`，以 `checked` 查看已收到回执、确认前台标记并且更新图层的次数。结果只标为 `incomplete`。退出后另取三份完整日志，去掉 `--progress` 核验结束记录。

若只想确认网络自然停顿时的表现，另用一套全新的单次工作区，保持上面的 `--compare-soak` 探针。Mac 使用默认均衡档，设置 `ZP_TEST_PAIR_COMPARE=1 ZP_TEST_PAIR_ONCE=1 ZP_TEST_PAIR_ROUNDS=0 ZP_TEST_PAIR_PASSIVE_SECONDS=600 QTEST_FUNCTION_TIMEOUT=900000`，不同时设置 `ZP_TEST_PAIR_OBSERVE_SECONDS`、选窗、切换视图或停顿注入选项。测试先选中一次指定的融合窗口，此后只核对心跳、图层和点选提示。不会再发键盘、鼠标或选窗操作。若有人接管则结束，不要在使用中的工作区进行测试。

```sh
python3 -B tests/e2e/check_trusted_live.py --single-use --passive 600 --require-gap VIEWER_LOG HOST_LOG PROBE_LOG
```

允许观察 10 至 1,800 秒。带 `--require-gap` 时必须实测到一次链路暂停。恢复后主机和查看端应确认新输入版本，在同一目标收到新图层，并继续保持等待点选至少 2.5 秒。去掉此参数可核对未发生停顿的空闲对照。两种情况都只验证恢复前后的显示和保护状态，不验证重新输入。

要另验恢复后的第一次输入，只有在无人使用的测试机、上述单次授权和 `desktop_probe.exe --compare-soak` 专用窗口上，才给 Mac 增加 `ZP_TEST_PAIR_AFTER_GAP=1`。仍须等完整静置期结束，发生恰好一次自然中断才会继续。测试先发一条必须被主机拒绝的滚轮请求，再明确点选原探针并提交一个固定的 `L;` 标记。若发生本机接管、失焦或目标变更则停止。核对 Windows 拒绝原因、实际前台标记、Mac 图层颜色变化以及无滚动副作用。

```sh
python3 -B tests/e2e/check_trusted_live.py --single-use --passive 600 --require-gap --after-gap VIEWER_LOG HOST_LOG PROBE_LOG
```

若同时核对交还后的键盘保护，在上述仅限专用窗口的配置中额外设置 `ZP_TEST_PAIR_AFTER_GAP_KEYS=1`，解析时追加 `--after-gap-keys`。静置阶段仍只有最初一次选窗。恢复并结束静置后，先确认滚轮被拒，再依次检查固定文字、Shift 按下和抬起是否均被主机明确拒绝。每次只发一个请求，收到对应的 `select-after-return` 才继续。Windows 探针不得收到任何修饰键或滚动消息，唯一文字标记必须来自重新点选后的操作，且当时 Shift 已松开。没有观察到中断、出现额外输入或缺少拒绝记录时，均不能判定键盘保护通过。

新测试账号必须先由 Windows 登录，确认主机已上线，再启 Mac 端的 `liveAccount` 或 `accountSessions`。Mac 应显示待核验的公钥。若 Mac 已直接上线，测试将退出并提示检查登录顺序，不会自动批准另一端。可以用 `python3 -B tests/e2e/check_enrollment_order.py build/server-qa/dist-target/release/zephpane-server build/mac/viewer_test` 在 Mac 单机回环检查两种误序，使用独立临时账号与内存密钥，不接触日常登录。

中继滚动可在隔离的自建测试账号中使用 `viewer_test liveAccount`。保持登录与无人值守均关闭，核对设备、公钥与双方代码。使用 `ZP_TEST_ACCOUNT_ONCE=1 ZP_TEST_ACCOUNT_ROUNDS=0 ZP_TEST_ACCOUNT_COMPARE=1`，在两端启用 `ZP_TRACE_TIMING=1`，只保存本地测试日志。示例取样参数为 `ZP_TEST_PAIR_PROFILES=balanced:auto:30,balanced:vp8:30 ZP_TEST_PAIR_SAMPLES=16 ZP_TEST_PAIR_WHEELS=120`。单步对照改为 30 格并设置 `ZP_TEST_PAIR_WHEEL_STEP_MS` 为 500～2000，每个滚动值都须在原尺寸图层上出现。核对实际传输路径、帧率上限和前台标记，结束后清理测试设备与隔离账号。检查命令中最后三个数字对应总段数、每段样本数、每段滚动格数。

```sh
python3 -B tests/e2e/check_account_live.py relay-udp --rounds 0 --single-use \
  --office 8 16 120 --sender viewer.log host.log probe.log
```

同一上限对照可以设置 `ZP_TEST_PAIR_PROFILES=balanced:vp8:30,custom:vp8:30:4200`。只有自定义画质接受第 4 项，单位 kbps。中继按主机报告的帧率上限、码率上限和实际编解码核对。自定义与均衡的分辨率策略、静帧参数有差异，不能据此单独归因。相同上限不代表相同实时带宽。

新日志的 `wheel-timeline` 每 30 格写一行，依次记录测试端发出、收到操作回执和向 Mac 窗口交付画面的相对纳秒时间。交付为 0 表示该编号未单独显示。`wheel_inputs` 逐格计算从发出到第一幅达到或超过该格的画面进入图层的耗时，另报回执和交付到图层的耗时。`wheel_p95` 仍只计独立可见的编号。旧日志缺少逐格时间，不补算这些数值。

另可做连续性测试。换新编号、全新工作区，Windows 端使用 `--compare-long`，35 分钟后自动停止，普通 `--compare` 仍为 15 分钟。Mac 只保留上面的地址、对应编号、平台、软件渲染和 `ZP_TEST_PAIR_COMPARE=1`，将轮次改为 `ZP_TEST_PAIR_ROUNDS=0`，加 `ZP_TEST_PAIR_OBSERVE_SECONDS=1200 QTEST_FUNCTION_TIMEOUT=2100000`。使用同一 QtTest 入口。它在首次授权及一次主动重连后，对指定前台测试窗口每秒至多发一项操作，不重试，记录是否被拒绝及恢复时刻。停止测试窗口并检查完整日志时给检查器加 `--observe 1200`。加 `ZP_TEST_PAIR_RESELECT=1` 可在测试中模拟网络恢复后用户重新选择同一窗口。此时给检查器同时加 `--reselect`，要求每次新选择都在恢复后发生，下一次新输入必须落到同一前台窗口。短测可另加 `ZP_TEST_OBSERVE_STALL=1`，仅阻塞当前测试进程 1.9 秒，至少观察 15 秒。正式软件不会主动替用户选择窗口。网络对照需独立记录两端到网关的往返，跨设备时钟未校准时不能直接相减。

长时前台输入使用 `--compare-workday`，测试窗 495 分钟后自动退出。控制端设置 `ZP_TEST_PAIR_OBSERVE_SECONDS=28800 QTEST_FUNCTION_TIMEOUT=29400000`，校验参数为 `--observe 28800`。每次测试都要核对终端回执和测试窗口实际收到的标记。发生意外失焦、输入被拒或超过 15 秒没有完成可见反馈时记录为失败。不要给正在使用的桌面安排前台长测。需要单独复查失焦时，在 15 秒以上的短测中加 `ZP_TEST_PAIR_RESELECT=1 ZP_TEST_OBSERVE_BLUR=1`，对指定窗口发一次失焦，再选择原窗口。人为注入与系统实际失焦分别记录。

### 临时离开普通桌面

使用新的隔离工作区和编号，在 Windows 开启 `--compare-long`。Mac 使用 `liveTrusted`、相同的地址和编号、`ZP_TEST_PAIR_ROUNDS=0 ZP_TEST_DESKTOP_WAIT=standard,desktop QTEST_FUNCTION_TIMEOUT=850000`。Windows 核对校验码后只给测试 Mac 保存日常办公授权。每次看到 `desk-await` 后，由操作者在 Windows 触发预先核对过的系统确认。看到 `desk-parked` 后在 Windows 处理提示。用例仅在普通桌面恢复且收到新的就绪通知后模拟一次「继续」，检查两端身份、原连接、新的输入版本、首个可见画面和重新选窗要求。要同时核对 Windows 日志中每轮的 `desktop=waiting`、`desktop=ready`、`desktop=resumed`。本项不验证远端操作安全桌面。清除本次测试设备的授权，结束主机与探针。不要记录系统提示的内容。

两端均启用 `ZP_TRACE_TIMING=1`，用 `python3 -B tests/e2e/check_desktop_return.py VIEWER_LOG HOST_LOG` 核对最后一次完整局域网试验。顺序与默认的标准融合、整屏不同时需指定 `--views`。核对器逐连接比较两端实际 ICE 地址、授权与事件顺序，输出不含地址。`ZP_TEST_DESKTOP_SWITCH` 另测首次授权和已配对只看，两者须结束共享。

如果还要验证返回后首次选窗，用六位十六进制编号（例如 `1650b3`，二进制中 1 的数量须为 6～18 个），Windows 探针改为 `--compare-return`。Mac 加 `ZP_TEST_DESKTOP_FEEDBACK=1`。保持主屏的专用探针可见，每次等待界面出现后才触发 Windows 系统提示。普通桌面返回后，测试先发送空文本，要求 Windows 拒绝。标准融合只选中标题和进程路径都匹配的探针，在确认选中后发送固定标记。整屏只在画面中的二进制编号与探针匹配时点击其中心，不向桌面键入文字。测试期间不要覆盖标记或切换前台。完成后关闭探针并给检查器追加 `--probe PROBE_LOG`。检查器逐次核对新轨道、输入版本、选窗前拒绝、选窗后的回执、前台窗口响应和图层变化。

### 设备页的真实双机操作

Mac 端还可从渲染后的工作区发起操作。准备与上文一致的 Windows 专用工作区和 `--compare` 窗口，重新选择一个编号。不要在个人工作区使用测试身份。

```sh
env QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QTEST_FUNCTION_TIMEOUT=475000 \
  ZP_TEST_HOME_AT='<Windows局域网IP>:48730' ZP_TEST_PAIR_TOKEN=15ac02 \
  build/mac/viewer_test liveDevicePage -maxwarnings 5000 -o viewer.log,txt
python3 -B tests/e2e/check_trusted_live.py --device-page viewer.log host.log probe.log
```

第一条命令等待 Mac 发现所填的 Windows 地址，经设备页开始配对。在 Windows 逐段核实本次代码，选择 7 天日常办公。观察 Mac 首次连接、重新加载同一临时偏好后的仅观看、再次重建控制端后的远程控制。每次均构造新的 Viewer、Shell 和 QML 引擎，在内存中交回同一个临时测试身份，模拟钥匙串成功返回的情况。该测试不读用户钥匙串。可选用 `ZP_TEST_HOME_RESTART` 指向尚不存在的本地检查点文件。出现 `home-await-restart` 后，从 Windows 托盘退出主机，记录 `qa-home-host-exited` 到主机日志，在同一测试工作区重开并追加日志。确认旧进程已退出、新进程自动待命后再创建检查点文件。该变体不修改 Windows 登录自启。仅在隔离的合成窗口完整覆盖测试主屏时，可另加 `ZP_TEST_HOME_CLICK=1`。如果 Windows 未同意切到目标窗口，测试器会按界面提示返回整屏，确认指定区域仍显示合成窗口底色后，在该处点一次再切回融合。联查同时要求相同目标、一次真实按下及一条前台标记。正式程序不会代点。在测试窗口仍可见时不要操作真实应用。等 Mac 结束后用停止文件关闭探针，撤销 Windows 测试授权并退出。取回三份日志再运行第二条命令。

### 原生窗口与传输

Mac 代理的独立交互检查用 `build/mac/ZephpaneFixtureAgent --fullscreen-probe`。它会让一个合成窗口进入并退出系统全屏，单独运行以免打断其他用例。成功时日志应含 `full=1 fits=1` 和 `restored=1`，即全屏按比例适配，退出后恢复无边框尺寸，没有向远端请求改大小。不计入默认 CTest。

经同意接管 Mac 桌面后，单独运行 `build/mac/ZephpaneFixtureAgent --dialog-probe`。仅用测试进程自己的窗口检查弹窗接收键盘焦点、关闭后返回原主窗和切到其他窗口后不抢回，另测暂停、只读、过期和拖动中等情况。成功时输出 `dialog open=1 restore=1 switched=1 guards=1`。实机 `clicks` 另核对 Windows 前台弹窗的直接归属，被禁用的主窗必须拒绝跟随请求。

两端脚本支持 `ZP_NONINTERACTIVE=1`，在 CTest 中排除标为 interactive 的用例。Mac 的 viewer_noninteractive 和 Windows 的 windows_workspace_model 使用 offscreen 和隔离配置。单独执行完整 viewer_test 即使选择 offscreen 仍会启动 AppKit 代理。不要在有人使用电脑时运行完整交互集。

可独立检查 Mac 配对身份的读取与创建分支。`keychain_memory.mm` 只在测试内把系统存取调用接到内存，使用三组固定测试数据，不连接真实钥匙串。正式版本人重开后的系统提示仍需实测。

```sh
mkdir -p build/qa
clang++ -std=c++20 -fobjc-arc -Wall -Wextra -Werror -Isession-core/native \
  tests/e2e/keychain_memory.mm -framework Foundation -framework Security -o build/qa/keychain-memory
nm -u build/qa/keychain-memory > build/qa/keychain-imports.txt &&
  ! grep -E '_Sec(Item|Keychain)' build/qa/keychain-imports.txt && build/qa/keychain-memory
```

导航的常规回归会检查侧栏按钮移入、离开和快速折返过程中背景色与透明度。要复核最终混合后的颜色，可额外设置 `ZP_TEST_HOVER_PIXELS=1`、`QT_QPA_PLATFORM=offscreen`、`QT_QUICK_BACKEND=software`、`QML_DISABLE_DISK_CACHE=1`，分别在 Mac 运行 `build/mac/viewer_test navigation` 和 Windows 的 Qt 开发环境运行 `build\win\win_workspace_test.exe navigation`。浅色和深色各在紧凑与展开布局下检查「设备」「允许本机被控」「应用」「设置」四个入口。`hover pixels` 依次输出主题、宽度、按钮、空闲色、停留色、采样次数、中间色次数、RGB 单通道最大越界值。只读取测试窗口的软件渲染结果，不截取用户桌面。

Mac 单项 `QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software build/mac/viewer_test agentInput frameTurns framePipe` 验证代理事件、焦点顺序、调度和像素交接。仅使用合成帧、回环和管道进程。普通 CTest 的非交互组包含 `framePipe:pipe`。独立的 `framePipe:shared` 还要求当前进程能创建并立即取消命名的 POSIX 共享内存。受限环境无法创建映射时，须分别记录两条路径的结果。原生图层、点击和鼠标指针仍需另外验证。

`image_link_test` 将实际图片编解码与内存设备配在一起，单独链接图片格式代码，不调用系统剪贴板。常规 CTest 运行本机回环 `clipboard_image_link`。额外的双机大图测试在专用局域网地址运行，两端使用同一构建。先在 Mac 运行 `image_link_test listen@<Mac局域网IP>:49003 viewer --large`，再在 Windows 运行 `image_link_test.exe dial@<Mac局域网IP>:49003 host --large`。确认双方路由、退出码和各自的 `sent=6 received=6 written=6 skipped=0`。覆盖 Mac PNG、Windows CF_DIBV5 和白底 CF_DIB 的往返、双向交替和撤权。最大单图 4096 × 2160。真实粘贴目标的格式选择及其他软件改写仍需现场测试。

另有手动启动的 `native_image_link_test`，不在默认 CTest 或发布包内。Mac 需要已登录的图形环境。Windows 需要能创建临时非交互[窗口站](https://learn.microsoft.com/en-us/windows/win32/winstation/window-stations)及其桌面。测试进程只在该站中读写，绝不切换用户桌面。Mac 用唯一命名的 NSPasteboard 和不显示的 NSTextView。任一测试环境创建失败时即退出，不回退到日常剪贴板。

1. 双端分开运行 `native_image_link_test --check`，确认测试区域没有旧数据，空白时可接收，12 个本地图样正常复制、读回和写入，过期写入被拒。Windows 上[系统序号](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getclipboardsequencenumber)为零时，仅当[成功打开剪贴板](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-openclipboard)、无所有者且[格式计数](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-countclipboardformats)确认为空时才建立空白基线，不通过清空剪贴板初始化。
2. 在独立局域网测试端口先运行 Mac `native_image_link_test listen@<Mac局域网IP>:49004 viewer --large`，再运行 Windows `native_image_link_test.exe dial@<Mac局域网IP>:49004 host --large`。两端一起替换为 `--large-reverse`，换用另一个空闲端口再测一次。先由 Windows 发图，第二轮改由 Mac 发图。程序只用生成的像素，不接收文件名或用户剪贴板数据作为源。
3. 每轮核对双方路由、退出码、6 次写入、6 次发送和零跳过。覆盖 24 位白底 DIB、带透明度的 DIBV5、PNG、TIFF、原生富文本插入、拖出前复核和撤权。实际应用粘贴与第三方剪贴板工具共存需另行验证。

Mac 可用 `ctest --test-dir build/mac -R '^viewer_(noninteractive|transfer_isolated)$' --output-on-failure` 单独复测。传入自定义构建目录时替换 `build/mac`。前者用本地回环验证配对、回写和窗口代理管道的事件顺序，另需单独绑定本机 UDP 48733。请串行运行 `viewer_noninteractive` 和 `viewer_model_and_signed_agents`，以免两个测试同时发现附近设备。后者运行传输工作区，使用临时文件、内存剪贴板与合成声道，不启用播放，并从测试环境移除启动 Finder 和截图的开关。两项均不能替代真实窗口、系统剪贴板和听感验收。

自建服务登录、签名公钥错误、设备批准、拒绝连接与单次协助可用独立试验。Mac 先构建 `server/deploy/qa.sh` 与 `service_test`，Windows 构建 `win_workspace_test`。最后两个参数是 `ssh win` 登录目录下的相对路径。仅临时转发两端回环端口，使用随机生成的账号和隔离的 Windows 设备密钥目录。单独运行 CTest 时跳过 `isolatedServer`。联测在核对会话票据和权限上限后结束，未连接桌面。媒体、续期与撤销另见 [check_service.py](tests/e2e/check_service.py)。

```sh
python3 -B tests/e2e/check_workspace_account.py \
  build/server-qa/dist-target/release/zephpane-server build/mac/service_test \
  ZephpanePhase1/round5/src/build/round5-win/win_workspace_test.exe \
  ZephpanePhase1/tools/Qt/6.11.1/msvc2022_64/bin
```

默认分测普通授权、普通拒绝、单次协助和拒绝后重新生成协助码。加 `--scenario assist-watch` 使用两个临时账号验证仅观看邀请、Windows 显示的授权范围以及禁止键鼠和文件传输的双端票据上限。另加 `--scenario expire` 单独等待 5 分钟，检查协助码过期后消失，在线状态保留，且能再次生成。均不改变系统时钟。

要复测同账号设备，改用 Mac `viewer_test` 作为第二个位置参数，在上面的命令前设置 `ZP_TEST_MEMORY_BOARD=1 QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QML_DISABLE_DISK_CACHE=1`，末尾加 `--scenario personal` 或 `--scenario pair-again`。这两项需要支持本人设备的测试服务，使用真实的会话协商与合成被控端。后者只在 Mac 临时设置中准备一条失效历史，验证 Windows 首次拒绝未授予权限，重新确认仅观看后连续五次连接中仅第三次经单独确认可控制，后续直连和自动重连均回到仅观看。不会读取日常账号或采集真实桌面。

切换分支后，先用 `server/deploy/qa.sh` 的项目内 Cargo 环境在 `server/` 执行 `cargo build --locked --offline --release`，避免两端连接旧测试服务。要快速核对两端保持登录、掉线恢复和退出，可用同一套构建运行下列命令。Windows 路径以本次测试机目录为例，程序只使用临时账号和隔离配置。

```sh
python3 -B tests/e2e/check_saved_login.py \
  build/server-qa/dist-target/release/zephpane-server \
  --viewer build/round5-mac/viewer_test \
  --host ZephpanePhase1/round5/src/build/round5-win/win_workspace_test.exe \
  --qt-bin ZephpanePhase1/tools/Qt/6.11.1/msvc2022_64/bin
```

演练版本切换时，把上面 `check_saved_login.py` 的第一个参数改成兼容的旧服务程序，再加 `--resume-server build/server-qa/dist-target/release/zephpane-server`。它只在各端独立创建的临时回环实例中切换。本次旧版基于 `23bbae1`，与新版的数据库结构相同。请勿将真实数据目录传给测试。自建服务的版本包可通过 [服务打包与验证](server/TESTING.md) 中的命令单独生成。

可选 `--scenario interrupt` 会暂时挂起本次创建的回环服务进程。Windows 工作区离线期间隐藏协助码和操作按钮，恢复后只接受新的确认。Mac 本机用 `python3 -B tests/e2e/check_service_idle.py build/server-qa/dist-target/release/zephpane-server build/mac/service_test` 验证待机时一至两次请求超时、断网期间撤销设备、旧指令失效、持续断网和写操作不重试。测试不改变系统网络，要求驱动脚本运行在支持进程暂停和恢复信号的系统上。

局域网空闲选路检查只在 UDP 可达的双机上显式运行。Mac 先运行 `build/mac/peer_test listen@<Mac局域网IP>:48731 viewer --idle-udp`，Windows 运行 `peer_test.exe dial@<Mac局域网IP>:48731 host --idle-udp`。配对后 15 秒没有画面或应用层消息，其后才发测试色块。两端须仅报告 `host/udp`，地址和端口互为反向，Windows 显示等待时长，两端收到加密确认。网络切换或 TCP 回退会令这项专项失败。另有 CTest `automatic_tcp_fallback`，以回环 TCP 候选完成初始验证和双向消息，再按正常协商验证直连画面。两项都不会采集桌面。

本机安装了测试用 coturn 时，可运行 `python3 -B tests/e2e/check_relay.py build/qa/turn-4.19.2/obj/bin/turnserver build/mac/relay_test --batched`。它让多条本地候选通知在首次处理前排队，核对 UDP 和 TCP 的强制中继、自动回退与直连优先。省略 `--batched` 可对照常规轮询。

单击诊断的离线自检为 `python3 tests/e2e/check_pointer.py --self-test build/mac/pointer_test`，使用合成记录，不会发送鼠标事件。需要现场诊断时，仅在该次 Zephpane 和 ZephpaneHost 进程设置 `ZP_TRACE_POINTER=1`，两端各自重定向标准错误到专用私有日志。Mac 代理继承主程序的环境，标准输出保留给窗口通信。取同一会话的一段，按顺序做一次左键单击和一次标题栏拖动后，可用以下命令核对。省略 `--expect` 时列出各次手势结果。

```sh
python3 tests/e2e/check_pointer.py viewer.log host.log --expect click,local-moved
```

脚本按会话代际、来源、轨道、几何版本、输入版本、手势和操作序号配对。单击应恰好入队一次按下和一次抬起，标题拖动应零次入队且 Mac 原点改变。每台设备只比较本机单调时钟。下一个图像提交或图层更新可能是已在传输的帧，同一子窗口也可承载多个控件。是否真正点击目标、Windows 矩形是否未变，仍需对照应用状态。Office 自绘标题栏的工具按钮走常规单击。搜索框和空白都返回标题命中时，只有原地按下、未拖动且原地抬起的单击会在抬起时成组入队，记录为 `ribbon-tap`。诊断不自动重试操作。新增 `pointer_trace` 行不含坐标、标题、正文、路径、句柄或密钥。其他应用日志应留在本机。

### 六应用 Agent 窗口与焦点

沿用下一节的六个专用文件，在已登录 Windows 测试桌面打开。使用单独的测试工作区，`agent-allow.txt` 仅列本次六个应用和 `uia_test.exe` 的完整路径，`agent-capture.txt` 只列 `uia_test.exe`。另行启动 `uia_test.exe --fixture` 与 `uia_test.exe --fixture-clear`。在 Mac 图形会话使用对应构建目录。

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QTEST_FUNCTION_TIMEOUT=420000 \
  ZP_TEST_AGENT_ADDRESS="$windows_ip:48730" ZP_TEST_AGENT_SAMPLE="$sample_id" \
  ZP_TEST_AGENT_APPS=Note,Code,VS,Word,Excel,PPT \
  build/mac/viewer_test liveAgentHandoff -o agent.log,txt
```

确认两端短码相同，仅在隔离工作区保存日常办公信任。本次额外选择「Agent 查询」「窗口截图」「Agent 操作」「后台 Agent」，向下滚动并单独勾选「Agent 单次接入」。五项仅本次生效。未选最后一项时，不应允许后台交接。

测试核实已配对设备的临时交接、专用控件读写、局部截图、受保护拒绝和暂停。真实应用只查找、激活、查询控件树与焦点。按窗口编号核对截图未授权、几何版本、前台状态和查询结果。结果中的 `inspected` 表示前台及两次查询成功且控件树非空，`with-focus` 单列实际返回焦点节点的应用数量。截断、焦点为空和编辑完成应分别记录。结束后检查临时凭据已清除，撤销测试配对。

### 区分误触、本机优先和手动暂停

两端打开 `ZP_TRACE_TIMING=1`，Windows 仅用空测试状态目录，默认安静期 3 秒。以同一个新编号分别启动 Windows 的 `desktop_probe.exe <编号>` 和 Mac 的 `ZP_TEST_CASE=priority ZP_TEST_TOKEN=<编号> ZP_TEST_PREP_ADDRESS=<Windows-IP>:48730 viewer_test livePreparation`。只给本次日常办公权限，核对两组代码。测试会在明确识别主屏中央的绿色测试窗后按住 Shift，仅在专门留出的空闲桌面运行。试验结束后从 Windows 停止探针，并退出主机。

- 收到 `WAITING FOR LOCAL PAUSE` 后，在 Windows 绿色窗口内离中心一小段距离点击一次，完整等待自动恢复。用 `python3 -B tests/e2e/check_trial.py priority-auto MAC_LOG HOST_LOG PROBE_LOG` 核查移动来源、按键释放、输入版本、安静期和拒绝旧操作。若使用其他远控工具代为操作，单独注明，不能替代物理设备实测。
- 长按对照用新的测试编号和工作区。照上一步在绿色窗口内按住鼠标约 4～5 秒，静止后松开，检查参数用 `priority-hold`。要核对按下期间的延长记录，且松开后须重新经过安静期。
- 本机接管及手动暂停的新记录另加 `--handback`。核对交还后窗口配置要求点选，拒绝过期及未选目标的输入后提示仍在，重新点选并收到文字回执后提示消失。老记录可检查原项目，不能证明提示状态。另运行 `appkit_surface` 检查前台提示、鼠标穿透及窗口激活时不会自动转移焦点。
- 使用 `ctest --test-dir build/mac -R '^appkit_(shortcuts|surface)$' --output-on-failure` 检查等待点选时的键盘与输入法。独立窗口仅接收构造的事件。在融合与整屏分别核对组合键、输入法预编辑和提交、整屏按键菜单、提示语和按键释放。恢复后来自上一轮长按的重复事件应失效，新按下的键仍可正常重复。该测试不代替 Windows 物理键盘接管。
- 默认整屏接管另加 `--priority-view desktop`。标准融合用新的工作区、编号和单次授权，启动 Mac 测试时加 `ZP_TEST_PRIORITY_VIEW=fusion`，检查命令加 `--priority-view fusion`。只选主屏上标题完全匹配的唯一探针，验证解码画面后点击。两种模式均要求在同一目标上完成接管与交还。
- 要同时验证交还后的滚动和缩放，另开一套单次授权工作区。Windows 改用 `desktop_probe.exe <编号> --priority-scroll`，Mac 在 `ZP_TEST_CASE=priority` 上增加 `ZP_TEST_PRIORITY_SCROLL=1` 和对应的 `ZP_TEST_PRIORITY_VIEW=desktop` 或 `fusion`。在上面的 `priority-auto` 或 `priority-hold` 检查命令追加 `--handback --priority-view desktop --priority-scroll`，标准融合将 `desktop` 改为 `fusion`。点选前直接向测试主机提交横纵滚动、缩放、移动，融合另测跟随焦点，每条都须拒绝。重新点选后仅允许一条正向滚轮到达前台测试窗口。另跑 `appkit_surface` 检查本机手势过滤和惯性，协议测试不能证明实体触控板手感。
- 在上面滚动用例中再加 `ZP_TEST_PRIORITY_KEYS=1` 并为检查命令追加 `--priority-keys`，可以验证远程按键的交还。初始按住的 Shift 须在本机接管时释放。点选前补发的 Shift 按下、抬起都须被拒绝。点选及成功滚动后再发一对，前台样本仅应收到最初与最后两组 Shift 消息，最终状态为松开。选项只能用于上述单次授权、专用测试窗口，分别保留短按与长按记录。
- 键盘对照改用 `ZP_TEST_CASE=priority-key`，此时 Mac 只执行两次点选与文字标记，不经按键通道按下 Shift。等 `WAITING FOR LOCAL PAUSE`，在 Windows 实体键盘按住左 Shift 约 4～5 秒后松开，保持绿色测试窗在前台。检查参数用 `priority-key-hold`。短按另开一轮，检查参数为 `priority-key`。独立窗口必须收到目标修饰键的按下和松开，主机须报告键盘来源。没有收到按键、只看到鼠标移动或超时的尝试均不能算通过。
- 另开独立会话重复，用共享条的「暂停远程操作」。收到等待恢复的消息后至少等 5 秒，确认仍为手动暂停，再点「交还操作」。上面的核查命令改用 `priority`。两种情况都要求探针只收到 A0 和 RET。
- 静止对照用下方六应用样本。保持其他操控端静止，工作期间不碰 Windows 输入设备。只有光标前后一致且无设备的纯定位报告确实指向同一像素时，才应看到 `absolute-motion cursor=same disposition=stationary`。未产生该事件时，只能报告文档是否保存成功。

### 六应用临时文档回写

Mac 端 `viewer_test officeSampleTargets` 检查窗口匹配规则。双机联测可用下方命令中的 `ZP_TEST_CASE=office-check` 先检查应用标识、样本名和图层，此模式只切换视图，不发送选窗、键盘或文字操作。使用 `office-edits` 时也会先检查六个窗口，要求均能唯一定位，逐次匹配每个应用对应的可执行程序或已登记应用标识，遇到模态遮挡、权限受限或目标变化时停止。

仅用于闲置的测试桌面。需要启用 Python 的 `python-docx`、`openpyxl` 和 `python-pptx`。先以 `python3 -B tests/e2e/check_office_edits.py create <不存在的临时目录>` 创建六份带随机样本号的文件。即使需要重跑也要重新生成，不能替换成个人文件。将目录复制到 Windows 的独立本地目录。用记事本、VS Code、Visual Studio、Word、Excel、PowerPoint 依文件名打开对应样本，保留 Excel 的 C5 选区，关闭启动提示。避免切到其他文档或修改焦点。

从独立 Windows 工作区选择「添加 Mac」。在 Mac 本地图形会话中执行下列命令，随后比对本次两段代码，在 Windows 只批准本次「日常办公」，不开启数据、Agent、高清或无人值守权限。

```sh
ZP_TEST_PREP_ADDRESS="$windows_ip:48730" ZP_TEST_CASE=office-edits \
  ZP_TEST_TOKEN="$sample_id" ZP_TEST_OFFICE_SAMPLES="$sample_id" \
  "$build/viewer_test" livePreparation >"$private/viewer.log" 2>&1
```

测试用窗口标题、进程名、窗口编号、几何版本和视频轨确认目标。通过普通融合键盘操作在源码和文字末尾追加标识，填写 Excel 单元格，在 PowerPoint 增加一页，然后分别保存。操作应答不明确时中止，先检查文件，不重复发送。把六份结果和 Windows 宿主日志复制到本机私有目录。用 `python3 -B tests/e2e/check_office_edits.py check "$sample_id" "$private/results" "$private/viewer.log" "$private/host.log"` 比对实际文档内容、两端 57 次激活和键盘操作的顺序与目标。该测试不调用 UIA，控件查询及授权交接另行检查。

### Office 标题菜单专项

Mac 侧另用 `build/mac/ZephpaneFixtureAgent --dialog-probe` 在自己的 AppKit 测试窗口验证弹窗获得焦点、恢复、首帧早于抬起、切换窗口、换轨、拖动和暂停。这个入口需要交互桌面，直接运行会将探针窗口前置。

现场用两份未保存的临时文档，在 Word 与 PowerPoint 各制造可撤消的操作。在 Windows 主机进程启用上述单击诊断。Mac 的标准融合窗口处于前台时，点一次「撤消」旁的小箭头，确认下拉菜单后按一次 Esc，确认菜单关闭。每款软件各测普通、⌘、Shift 和较长的单击。测试期间不操作其他弹窗，完成后核对两侧临时文档内容及选中位置。结束共享后可离线检查一次连接里的全部菜单来回，按实际次数填写参数。

```sh
python3 -B tests/e2e/check_menu.py host.log --menus 8 --owners 2
python3 -B -m unittest discover -s tests/e2e -p 'test_*.py'
```

每次需见到同一手势按下抬起、菜单获焦、一对按键和原窗复焦。日志不记录键值，实际按了什么和画面变化须另外观察。焦点离开时 Windows 可能抢先释放按键或鼠标，之后的网络抬起仍为 `ok=0`，只有完全匹配已清理动作时才另标 `released=1`。校验器要求对应的清理记录存在。它不替代一般单击的双端校验。

运行 `ctest --test-dir BUILD_DIR -R permissions_and_local_priority --output-on-failure`，将 `BUILD_DIR` 换成对应系统的 CMake 构建目录。用合成时间序列检查 100,000 组微小位移、160 和 161 毫秒的累计边界、点击接管、安静时长和旧指令拒绝。

Windows 另运行 `ctest --test-dir BUILD_DIR -R windows_caption_hit_testing --output-on-failure`。`win_hittest_test.exe` 在七种布局逐轴遍历归一化坐标，检查静止上报、相邻像素、实体设备标识、按钮和滚轮。消息窗口自测嵌套标题、标签、负坐标、越界、目标变化、命中错误和无响应。不会显示窗口或移动指针。真实鼠标和触控板仍须分开测试。

另有双机辅助功能专项，仅在专门测试目录和已交接的桌面上运行。Windows 在同一个已登录会话分别启动本轮的 `uia_test.exe --fixture-clear` 和 `uia_test.exe --fixture`，各重定向输出。两种测试窗口分别是公开样本和带模拟密码栏的样本，三分钟自行退出。保持测试目录默认的 3 秒人工优先。仅在测试目录把实际 `uia_test.exe` 的完整路径写入 UTF-8 的 `agent-allow.txt` 和 `agent-capture.txt`，每个文件只写这一行。不要修改日常使用目录。Windows 用 `ZephpaneHost.exe dial@<Mac局域网IP>:48732 <测试目录>\blacklist.txt` 连接。确认两端代码后，本次只选默认四项及 Agent 查询、窗口截图和 Agent 操作。

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software ZP_TEST_MEMORY_BOARD=1 \
  ZP_TEST_PREP_ADDRESS="listen@${MAC_LAN}:48732" ZP_TEST_CASE=agent \
  ZP_TEST_TOKEN="$TOKEN" ZP_TEST_AX_REFRESH=1 \
  build/mac/viewer_test livePreparation >viewer.log 2>&1
python3 -B tests/e2e/check_trial.py agent viewer.log host.log clear.log \
  --masked masked.log --ax-refresh
```

Mac 先运行第一条命令等待连接。TOKEN 与下方 clicks 的格式相同。待两端完成后运行第二条核对。刷新专项用测试专用代理检查六次操作，使用普通点击与辅助功能按下各三次，并在两次点击后确认人工优先期结束会自动重新获取可用操作。每次旧控件立即失效，读取第一份非空结果并用 Windows 控件状态交叉确认。不会向系统全局发送模拟事件，产品代理不支持此类测试命令。旧版没有六次读取的记录时省略 `--ax-refresh`，仅复查原有项目。

另有需要接管双端桌面的 `clicks` 专项，不随 CTest 自动运行。Windows 启动 `click_probe.exe <本次随机的 6～24 位小写十六进制串>` 并单独保存标准输出。只用测试账号和空白文档，无须打开或保存真实文件。两端仅本次进程设置 `ZP_TRACE_POINTER=1` 并分别保存诊断输出。Mac 运行下方命令，Windows 端连接并核对本次配对，只授权默认整屏、融合、键鼠和应用启动。结束前不要干预测试窗口。需要提前停止时在测试进程工作目录创建 `stop-<本次串>.txt`。日志需保存在专用测试目录，切勿外传配对码。

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software ZP_TRACE_POINTER=1 \
  ZP_TEST_PREP_ADDRESS="listen@${MAC_LAN}:48732" ZP_TEST_CASE=clicks \
  ZP_TEST_TOKEN="$TOKEN" build/mac/viewer_test livePreparation >viewer.log 2>&1
python3 -B tests/e2e/check_pointer.py viewer.log host.log --probe click-probe.log
python3 -B tests/e2e/check_trial.py clicks viewer.log host.log click-probe.log
```

测试专用 Mac 代理只在指定的 `click_probe.exe` 和匹配的标题、轨道、代际上生成固定手势。经实际输入链路送达 Windows 原生按钮，依次验证刚输入后的关闭及取消、切窗后的关闭及保存、拖动 Mac 标题后的关闭及不保存。成功需六组按下、抬起和按钮通知各一次，标题拖动仅改变 Mac 位置，Windows 原窗口的矩形与视频轨保持不变。用 `check_trial.py clicks` 另查同次 ICE、会话代际、前台激活、发布轨道、几何、点击编号、目标与三弹窗的进入和返回。主窗口在对话框中不可用，三次向它发起的焦点请求均须失败且焦点保持在当前对话框。查看端不打印成功的移动回执，单独核对标题按下和松开之间的主机移动记录。探针仅写原生按钮事件和本机毫秒，必须保留同一次的三份日志，不能仅凭探针中的按钮次序区分两场成功测试。这个用例不能代替真实记事本或资源管理器操作。测试代理和测试窗口程序不进发行包。

验证程序坞同名窗口时，Windows 使用 `desktop_probe.exe <本次串>` 的两扇窗口，分别放在主屏和扩展屏。双端开启 `ZP_TRACE_TIMING=1`，只授权本次日常办公。在上面的命令里改用 `ZP_TEST_CASE=dock`。Mac 第一次选窗后，按日志提示在系统 Dock 的应用菜单依次选第 2 项和第 1 项。设 `ZP_TEST_DOCK_MENU=1` 可在测试代理内通过 AppKit 触发同样的菜单项，结果标为 `appkit`。这两种操作方式分开验收。测试期间别切换前台。退出探针后执行 `python3 -B tests/e2e/check_trial.py dock-keys viewer.log host.log desktop-probe.log`。核验三次 AppKit 可见焦点、Windows 的目标激活和两次实际标记。历史日志使用 `dock`，缺少焦点证据时单列为 0。

单窗延迟与积压反馈专项沿用上述地址和单次办公权限。Windows 只开本轮的 `desktop_probe.exe <本次串> --media` 探针，分别记录它与 Host 的输出。Mac 在 `clicks` 命令中改用 `ZP_TEST_CASE=media ZP_TEST_BACKLOG=1`。在 50 次图层计时、静止和唤回测试之后，Mac 向刚恢复的新轨道连续提供两次模拟的 220 毫秒积压读数。查看端应只发一次，Windows 的报告数应增加一次。用 `python3 -B tests/e2e/check_trial.py media viewer.log host.log desktop-probe.log --backlog` 验证。此项要求两端在同一局域网选中 `host/udp`，省略测试变量和检查开关可只做原始计时。指定软件编码用 `ZP_TEST_VIDEO=vp8`。

双端桌面可用于测试时，可将上面的 `clicks` 换成 `windowload`。Windows 另开控制台，运行 `window_load_probe.exe <本次串> > load-probe.log`，等日志显示 9 个窗口就绪再连接。测试仅使用本次串命名的 9 个 Win32 窗口，独立绘制三份持续滚动的表格与六份静态表格。窗口数量从九减至三、一，测完关闭自己的窗口。中途可用相同的停止文件或等待 10 分钟上限。测独立订阅时先用专用的测试状态目录把其他已打开的应用加入排除列表，不要关闭用户应用。整屏本身仍显示完整桌面，应在无敏感内容的已登录环境运行。

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software ZP_TEST_MEMORY_BOARD=1 \
  ZP_TEST_PREP_ADDRESS="listen@${MAC_LAN}:48732" ZP_TEST_CASE=windowload \
  ZP_TEST_TOKEN="$TOKEN" ZP_TEST_QUALITY=balanced ZP_TEST_VIDEO=auto \
  build/mac/viewer_test livePreparation >viewer.log 2>&1
python3 -B tests/e2e/check_trial.py windowload viewer.log host.log load-probe.log
python3 -B tests/e2e/analyze_windows.py viewer.log host.log --probe load-probe.log --isolated
```

每轮换一个随机串，流畅档用 `ZP_TEST_QUALITY=smooth`。可选编码为 `auto`、`vp8` 或 `avc`，实际编码以统计中每个窗口的值为准。`--isolated` 要求每个采样点的总订阅数恰好等于该组测试窗数量。测额外窗口同时存在的情况时省略此选项，保留统计中的 streams 和额外负载说明。估算实操延迟时不要直接使用含固定 220 毫秒观察时间的 activatedWithWaitMs。额外的 `ZP_TEST_BURST=1` 或 `8` 会在采样前做八次模式往返。在分析命令末尾加 `--burst` 要求八次全部有记录。用原生九窗做长测时，给控制侧进程设置 `QTEST_FUNCTION_TIMEOUT=535000 ZP_TEST_BURST=50`，分析时使用 `--round-trips 50`。每轮顺序切回桌面再切到融合，等九窗都呈现。检查器核对 101 次模式确认、50 次用时和 500 条新轨道。两端分别按顺序检查发布及首帧，每个首帧须在该轮计时结束前出现。

加 `--continuous` 还要求 9、3、1 窗各阶段的采样时间单调且落在区间内，整轮没有心跳超时或等待控制回复。每个滚动窗口的连续两次图层确认间隔不超过 500 毫秒，计入采样边界。原生多轮模式另核对办公授权的权限值和会话起止、模式代次、22 次激活的次序与 Mac 的实际前台确认。`commands.accepted` 统计成功的操作，`commands.rejected_after_switch` 单列紧随模式切换被拒的可见性、心跳或报告消息。发生过停顿、人工接管或重试的场次另行保留不带此开关的报告。测试程序不进用户包。

单独测 Windows 采集启动时，在已登录的测试桌面运行 `build\win\capture_reopen_test.exe --compare`，构建目录按实际路径替换。它仅建立和采集两个自己的纯色窗，不连接其他机器。预热一次后按每次新建、组内复用、组内复用、每次新建各 16 次执行，每组都从新设备开始。检查第一帧的两个色块，其中一个在另一窗口覆盖区内。逐次列出初始化、首帧、关闭、进程句柄数和工作集。所有样本匹配才输出 `verified=64` 并返回 0。计时和资源趋势需另行比较。同一程序改用 `--identity` 时，在前一次采集会话已关闭的间隙更换颜色和尺寸，两次故意提供另一扇窗的引用，检查新窗口不接收旧引用。后 60 次使用同一目标时也必须看到新尺寸、新颜色。此程序不参加默认 CTest，不装入用户包。

Windows 打开一扇文件资源管理器测试窗口后，运行 `host_test.exe --explorer-scope` 可以检查旧版可执行文件路径的排除项。程序仅在内存构造偏好，核对实际应用目录和融合窗口的可见、排除和恢复状态，不发布画面、不写用户配置。成功时输出检查、改用新标识和恢复的窗口数。没有可见的资源管理器时返回 112，不能计作已验证。普通 `host_test` 只用测试目录与合成目录进行排除项回归。

排查本机停顿时，可以只在该次 Windows 被控进程设 `ZP_TRACE_TIMING=1`。标准错误中的 `slow_host` 标记相邻检查点间大于等于 80 毫秒的区段，包含本机计时器读数和间隔。`wait` 包含调度等待，`publish` 包含建轨和界面信息发布。长间隔不能单独证明具体函数或硬件发生故障。与 `ZP_TRACE_POINTER` 一样默认关闭，测试后退出该进程即可。

对照编码与响应时间时，在下表 load_test 两端命令最后追加同一个参数。使用 `--vp8` 或 `--avc` 发送 30 秒 1080p 合成画面。使用 `--vp8-active30`、`--avc-active30`、`--vp8-active60` 或 `--avc-active60` 加入控制路径和图内标记。echo 统计指令往返，decode 从 Mac 发出指令计到第一张携带新标记的解码画面。均用 Mac 单调时钟，未涉及 WGC、实际输入注入或屏幕显示。无这些参数的 load_test 会打开真实测试窗口。

将 `active` 改为 `paced` 会在画面持续积压时反馈给发送端，临时降低提交频率。日志的 submitted 是发送端真实提交帧数，missed 是没有单独看到的操作标记数，backlog 是基于 RTP 时钟的相对积压估计。缺少任何标记会在正常结束握手后报告失败。没有触发反馈的试次不能用于判断限帧是否有效。

对照传输期间的操作响应时，两端给 `paced` 参数加同一个后缀。`-upload` 从 Mac 发到 Windows，`-download` 相反。可选 `-512` 和 `-2048` 对应界面的 512 KiB/s 和 2 MiB/s，不加数字时使用 768 KiB/s。无上传或下载后缀的组不启用文件通道。只使用新建的临时目录和自动生成的数据，结束时清理。示例在两台机器分别运行，Mac 先启动。

```sh
build/mac/load_test listen@<Mac-IP>:48857 viewer --vp8-paced30-download-512 >viewer.log 2>&1
```

```bat
build\win\load_test.exe dial@<Mac-IP>:48857 host --vp8-paced30-download-512 >host.log 2>&1
```

两端退出码均应为 0。取回 Windows 日志，在 Mac 运行 `python3 -B tests/e2e/check_comparison.py --require-timing --require-quality vp8-paced30-download-512 viewer.log host.log`。脚本核对两端临时设备公钥、方向、实际 ICE、编解码路径、样本字节数与 SHA-256。两端各自核对完整内容。文件与视频用同一连接，第三秒开始传，按限速准备约 16 秒的数据。全程测量另取第 4 至 18 秒发出的相同节奏的指令作为对照区间，记录 P50、P95 和 P99。并发时要求区间内每个采样点都在传输中，且传输进度至少推进文件的一半。区间较短，尾延迟尤其容易受偶发停顿影响，需交替顺序复测。所有数据均止于解码。

逐条记录中，Windows 的 `wait_ms` 从取到指令计至第一张包含标记的合成图开始生成，`submit_ms` 包括画图、转换和推送调用。Mac 的 `echo_ms` 是控制往返，`decode_ms` 计至读到相应画面，`extra_ms` 是相对本轨最快到达的额外时间估计。用同一条指令和帧号匹配两端，避免跨电脑直接相减时间戳。检查器还会重新计算百分位。仅复核没有逐条记录的旧档案时可省去 `--require-timing`。

使用 `--require-quality` 时还核对每一帧左侧固定区域的 1536 个取样点，包含一像素线及两侧、底色和深色条纹。返回 RGB 三通道平均绝对误差和均方根误差，单位为 0～255 色阶，并统计任一通道偏差大于 15 的像素占比。比较同一张测试图的编码结果时保留相同编码器、分辨率、场景和速率。采样不包含显示器缩放，也不能代替真实文字观感。无该记录的旧版日志可省去这一开关。

无损补偿的独立联测在 Mac 执行 `build/mac/peer_test listen@<Mac-IP>:48735 viewer --detail`，Windows 执行 `build\win\peer_test.exe dial@<Mac-IP>:48735 host --detail`，两边分别留日志。测试刻意等第二张图解码后才确认第一张，检查两张图都能正确显示所需的像素。两端退出码为 0 后运行 `python3 -B tests/e2e/check_stream.py detail viewer.log host.log`，核对四种尺寸、交错确认、收发字节数、临时公钥和 ICE。未启动界面，也不检查显示器缩放。

从静止图切回视频时，两端把上面命令的 `--detail` 换成 `--motion`，检查脚本模式随之换为 `motion`。仅在 Windows 有 Media Foundation H.264 硬件编码、Mac 有 VideoToolbox 硬解时，另测 `--motion-avc` 与 `motion-avc`。每次只改变一次合成画面并停下，等待无损图确认，再开始下一次。8 次中偶数轮将控制端处理恢复通知延后 65 毫秒。检查通知前的画面仍被挡住，随后先看到新视频，再收到无损图。显示时间只测到视频帧从接收队列取出，未计入实际窗口绘制。

无桌面联测可用 `stream_session_test`。仅发送合成像素与计数器，无系统输入、桌面捕获和文件授权。先运行 Mac 命令，Windows 使用相同模式拨号。每次生成临时设备密钥，结束时交叉核对两端 local 与对侧 accepted 的公钥、实际 ICE 路径、退出码与 done=1。Windows 发送视频，Mac 发出模拟命令。两端各自统计耗时，不跨机相减。

```sh
build/mac/stream_session_test listen@<Mac-IP>:48776 viewer --stall
```

```powershell
.\build\win\stream_session_test.exe dial@<Mac-IP>:48776 host --stall
```

- `--loopback` 作为唯一参数，约 10 秒，同一进程按双方身份运行。CTest 已包含。
- `--stall` 在接收端暂存 3 秒回执与模拟输入，恢复后再提交一条过期输入。确认旧代际全部拒绝，新代际能看到画面变化。此项未切断网络或模拟 ICE 重连。
- `--duplex` 依次暂存两个方向的控制消息，各 3 秒。两端各用自己的单调时钟。即使收不到主机暂停通知，Mac 也应出现两组 `viewer_hold=1` 与 `viewer_hold=0`。需收到暂停之后的新探针并由主机确认，不能以积压的单向消息恢复。单机可直接运行 `stream_session_test --duplex`。
- `--lose-host` 和 `--lose-viewer` 仅限两份独立测试进程。完成身份确认和至少 10 条模拟操作后，指定的测试进程直接退出，跳过关闭握手。该端应记录 `loss=exit`，另一端记录 `loss=observed`、停止输入用时及终止事件。终止后不可发指令或读取画面。无需修改网卡或防火墙。两端均应返回 0，再用同端口运行 `--duplex` 检查能否重新配对。
- `--matrix` 在 960 × 540 下依次运行 1、3、9 路和 9 路换轨，每组 20 秒。每 1.8 秒轮换活跃窗口，前后台目标分别为 30 和 12 帧。检查轨道标记、指令到首张对应画面的时间与每轨最低接收数。
- `--office30`、`--office60` 沿用四阶段轮换，分别使用均衡和流畅的局域网帧率与码率上限。第一路为 1920 × 1080 的硬件 H.264，其余为 960 × 540 的 VP8，第四阶段替换第一路。Windows 必须有 Media Foundation 硬件编码器，Mac 必须能用 VideoToolbox 硬件解码。首次画面出现前仅确认心跳并计数，从首幅画面可用后才发送模拟指令。用 `python3 tests/e2e/check_stream.py office30 <Mac日志> <Windows日志>` 或 `office60` 核对每个阶段、每条轨道、两种编码的响应数和心跳总数。不含系统采集、静止图、真实输入与显示。
- `--matrix-fifo` 用相同负载对照按窗口序号提交的旧策略。使用同一对二进制依次测 fifo、matrix、matrix、fifo。只有前台和至少一个后台在同一轮到期时才记录主机的 `queued`（本轮开始到前台合成帧开始处理）和 `submitted`（本轮开始到前台提交结束），单位均为毫秒。与接收端 `decoded` 单独报告。校验工具按实际模式传入 `matrix-fifo` 或 `matrix`，不要混用。
- `--soak` 连续 12 小时，`--workday` 连续 8 小时。前两组为 1、3 路，之后为 9 路，每组 120 秒。第三组后每次替换一路，320 × 180，前后台目标为 8 和 2 帧。仅开头注入一次与 stall 相同的积压。保留日志，单独记录掉线、过期操作、画面损坏或未完成的试次。8 小时按下方同一流程运行，两端用 `--workday`，检查器用 `workday`，要求 240 个完整阶段。两种都使用合成画面，不能替代前台输入长测。
- 排查反馈图案数量差异时，双方可单独使用 `--trace30`，按相同负载运行 15 组，共 30 分钟。使用 `python3 -B tests/e2e/check_stream.py trace30 VIEWER_LOG HOST_LOG`。仅此模式按合成图案编号记录发送、接受、首次提交源画面及首次识别，允许跨阶段解码。逐项检查两端各自的时间、事件先后和计数。编号必须唯一，超过 16 位即失败。未收到结束记录时可加 `--progress`，仅看分段计数。短测不能计入 8 或 12 小时的结果。

短测结果中的 `trace.replaced_count` 指下一条已接受的命令先于上一条的首次出图到达。`waiting` 为结束时尚未首次出图的编号。`unmatched_count` 只表示 Windows 已经提交过带此编号的源画面，Mac 没有识别到对应图案。两份日志的时钟独立，不能相减推断单向延迟。合成画面反馈差值不能直接作为键鼠丢失数或网络丢包数。

长测途中可对两端日志快照运行 `python3 -B tests/e2e/check_stream.py --progress workday VIEWER_LOG HOST_LOG`。12 小时用 `soak`。仅核对已写出的分段、会话身份与路由。以 `common_intervals` 为双方已记录阶段数，`worst_interval_p95_ms` 为各阶段 P95 中的最大值。显示 `incomplete` 的结果不能用于验收。结束后取完整日志，去掉 `--progress` 重新检查。

长测的 `markers` 只比较双方都写完的阶段。每段的有效、拒绝和过期控制计数应当逐项相同。`unmatched_at_boundary` 是该段结束时累计有效命令数减去已解码的不同标记数。`returns_to_zero` 记录差额归零的次数，`intervals_since_alignment` 记录连续未归零的段数。视频与回执分别传输，图案可跨段解码，也可能在采集前被下一次更新覆盖。差额不能直接用作丢包数或操作拒绝数。

新增的 `marker_draws` 单独核对主机测试窗口。每条已接受命令只计一次。下一次活动轨道提交前已被覆盖的计入 `replaced_before_draw`，生成过至少一张对应图像的计入 `drawn`，当前还没生成的计入 `waiting`。只有完整结束后才计算 `drawn_without_match`。它包含主机提交后未在查看端匹配的图案，不能进一步区分编码、传输和解码。旧版日志缺少三项计数时保留原有统计。

12 小时测试两端都用 `--soak`。记录两端独立的起止时间、构建号与退出码。结束后把两份原始日志放在同一台机器上，运行 `python3 -B tests/e2e/check_stream.py soak viewer.log host.log`。检查 360 个阶段的每轨最小帧数、累计收发、耗时、命令与解码标记、内存和帧间隔分布。两端分别验证暂停与恢复必须成对，查看端还核对本地计时和有效恢复探针。超时次数不要求两端相同。只剩单侧日志、缺阶段、缺结束记录或恢复未完成时，保留该轮数据并注明缺失项。用 `python3 -B -m unittest discover -s tests/e2e -p 'test_*.py'` 复核校验脚本的正反例。

双机日志各自在运行测试的设备上保存，避免 SSH 输出中断导致缺行。用 `python3 tests/e2e/check_stream.py duplex viewer.log host.log` 交叉核对临时公钥、阶段计数和恢复结果。其他双机模式用对应参数去掉前导的两道短横线。脚本输出摘要，不打印临时公钥。另核对两端退出码。日志中的 `gap` 按事件循环、视频提交、解码、探针接收和确认分开。各端采用单调时钟测时，UTC 仅用于对齐外部观察。

两端先完成各自的构建。先启动 Mac 命令，再从 Windows **当前用户桌面**运行对应命令。替换 `<Mac-IP>`。测试进程自行退出，窗口采集测试只创建和捕获专用色块窗口。

| 验证 | Mac | Windows |
| --- | --- | --- |
| VP8、双向回执、同一窗口遮挡后变色 | `build/mac/peer_test listen@<Mac-IP>:48736 viewer --wgc` | `build\win\peer_test.exe dial@<Mac-IP>:48736 host --wgc` |
| 1、3、9 窗负载及资源回收 | `build/mac/load_test listen@<Mac-IP>:48737 viewer` | `build\win\load_test.exe dial@<Mac-IP>:48737 host` |

构建工具包固定版本、来源与通知文件见[第三方说明](THIRD_PARTY.md)。自建账号续期、强制中继可在隔离环境中复测。公开服务部署与真实跨网验收另行安排。变更传输时须保留源实例、授权代际、几何版本、操作回执、视频轨失效和独立代理所有权，并重跑上述测试及 T01–T13。

另有两项需要同一局域网两端配合的 QtTest。第一项在 Mac 运行 `QT_QPA_PLATFORM=offscreen ZP_TEST_VIEWER_ADDRESS=listen@<Mac-IP>:48738 build/mac/viewer_test liveWindowsCapture`，再在 Windows 交互桌面运行 `build\win\peer_test.exe dial@<Mac-IP>:48738 host --viewer-fixture`。第二项在 Mac 运行 `QT_QPA_PLATFORM=offscreen ZP_TEST_DENIAL_ADDRESS=listen@<Mac-IP>:48739 build/mac/viewer_test liveConsentDenial`，在 Windows 运行 `.\tests\e2e\deny-local.ps1 -HostExe <已解压的ZephpaneHost.exe完整路径> -MacAddress <Mac-IP>:48739`。将占位符连同尖括号替换为实际值。后者只拒绝测试进程自己的授权对话框。实测结果见[双机验证记录](tests/e2e/RESULTS.md)。

离线写回测试可用 `QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software build/mac/viewer_test scopedWriteback transferCenter`。仅当已同意专用样本写回时才单独运行 `liveWriteback`。先生成一次性 32 位小写十六进制标记。在全新的 Windows 测试状态目录中放置空的 blacklist.txt，子目录 Exchange 仅有 Sample.txt。文件用 ASCII 写入 `Zephpane exchange <标记>` 和一个 LF，不含尖括号和 BOM。Mac 设置 `ZP_TEST_WRITE_ADDRESS=listen@<Mac-IP>:48732` 和 `ZP_TEST_WRITEBACK=<标记>` 再运行 `viewer_test liveWriteback`，Windows 用 `ZephpaneHost.exe dial@<Mac-IP>:48732 <专用状态目录>\blacklist.txt` 连接。核对两端代码，勾选整屏桌面、发送文件、接收文件和允许写回，取消其余项。请勿选择其他目录。看到 `await revocation` 后从 Windows 点「停止数据共享」，不要直接断开。确认两端返回 0，并核对原件备份、第一份修改和冲突副本。测试仅在权限、范围和样本均匹配后才写回。详见[现场复测](tests/e2e/2026-12-13-computer-use.md)。

### Finder 文件打开与拖放

在已登录且未锁定的 Mac 图形会话中执行以下命令。将两行中的 `build/mac` 换为同一构建目录。测试专用的快捷方式程序不随默认目标构建。

```sh
cmake --build build/mac --target Zephpane viewer_test ZephpaneFixtureShortcut
python3 -B tests/e2e/check_finder.py build/mac
```

脚本在构建目录临时签名独立的测试应用，经 Launch Services 验证快捷方式打开单个文件、多个文件和无文件启动。另用 AppKit 校验拖出时的文件与目录类型、过期请求和目标冲突。测试使用回环连接，未覆盖用鼠标从 Finder 拖入真实 Windows 应用并保存的全过程。

### 打包版 MCP 会话复核

在两端使用专门的测试工作区。Windows 仅对计算器开放查询，对 [uia_test 两个合成窗口](tests/e2e/uia/README.md)开放查询和截图。核对本次连接后从 Mac 的 Agent 中心建立无操作权、可申请截图的临时客户端。用界面配置中的 command 和 args 的第二项分别替换下方可执行文件和配置路径。不要打印或复制票据正文。

```sh
python3 -B tests/e2e/check_agent_session.py "$VIEWER" "$CONFIG_PATH" read
python3 -B tests/e2e/check_agent_session.py "$VIEWER" "$CONFIG_PATH" fixtures
```

read 需要可见的计算器，fixtures 还需同时运行 --fixture 和 --fixture-clear。在整屏、后台、融合分别执行。点「显示画面并接管」后用 paused 代替 read。恢复后撤权，用 revoked 验证原配置不可再用。融合中另建一份只选计算器、无截图无操作的配置，用新路径运行 limited，切回整屏后检查 revoked。只读测试不会自行改动授权，结束后恢复 Windows 应用范围。
