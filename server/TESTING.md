# 自建控制平面验证记录

2026-12-13 · 内部候选 0.1.0 · 仅记录 `server/` 独立工作区与本机回环。远程测试机的实际部署由跨端报告记录。所有账号、设备、密钥、证书、信令和节点用量均为测试临时生成。

## 可复跑命令

从源码的 `server/` 目录开始。首次取得目标依赖时给前两条命令添加 `--fetch`。完整复跑使用锁定离线缓存。

```sh
deploy/qa.sh
deploy/build-linux-macos.sh
python3 -B deploy/verify_packages.py  # 可加 --output 指定本轮独立输出目录
ZP_TEST_BINARY="$PWD/../build/server-qa/dist-target/release/zephpane-server" node --test tests/renewal.mjs
```

| 项目 | 结果与边界 |
| --- | --- |
| Rust | `cargo fmt --check`、`cargo clippy --locked --offline --all-targets -- -D warnings` 通过。`cargo test --locked --offline` 7/7。核验登录前签名时间与当次启动、随机请求的绑定，独立的签发限流不占登录预算。模拟时间覆盖双方较早到期、续期绝对上限、心跳、待确认超时、临时码失效与账号速率 |
| 发布构建 | macOS arm64 和 Linux x86_64 musl 静态 PIE 均通过。Linux 检查 ELF 机器码，无 `PT_INTERP` 与 `DT_NEEDED`。macOS `codesign --verify --strict` 通过，为 ad hoc 签名 |
| 进程测试 | `node --test tests/*.test.mjs` 9/9，均使用本机原生发布版。静态页面通过小型 DOM 替身操作，含三语、初始化、邀请、限额、撤销与不可信文字显示。未打开实际浏览器 |
| 密钥和会话 | 两台同账号设备和异账号临时协助者。独立签名、错误密钥、错误实例、过期、重放、重复授权、撤销、恢复、仅获准权限和旧状态拒绝。另跑 50 轮双向同时申请，每轮只建立一条会话 |
| 信令与代理 | 加密 offer/answer、候选队列 16 条上限与确认后恢复、过大消息拒绝。临时私有 CA 下的本机 HTTPS 反代、WSS 升级与签名心跳，错误 CA、错误主机名和不匹配的 Host、Origin 分别拒绝 |
| OIDC | 本机合成 HTTPS 身份服务，授权码、S256、nonce、签名和主体映射成功。拒绝错误验证器、签发者、受众、授权方、签名、时间和失效事务。没有连接真实组织身份提供方 |
| 中继 | 独立重算 HMAC-SHA1 凭据，验证停用、无报告、过载、用量限额、预约和拒绝旧上报。未运行 coturn 或实际发送 TURN 媒体 |
| 数据与运维 | 独占锁、私有文件权限、坏快照、错误配置、时钟回退、旧备份恢复后拒绝旧身份、模式 1 → 2、拒绝未知未来模式。管理员页及数据库抽查未出现合成信令正文、账号口令、登录令牌或媒体指纹 |
| 包复核 | 两目标各包含 239 个依赖许可目录，重复打包逐字节相同。解包后清单校验分别通过 464 和 470 项，macOS 解包版的 `deploy/smoke.py` 在隔离目录再次通过 |
| 部署配置 | 使用 Ruby YAML 解析器核对两个 Compose 文件的只读、主机网络和端口结构，未调用 Docker。nginx 配置为示例，代理测试使用独立的 Node 回环反代 |

## 实际时间续期

北京时间 2026-12-13 10:14:17.332 至 10:19:27.760，macOS arm64 分发二进制在本机回环运行同一组模拟设备。持续约 310.43 秒，共 62 轮双端签名轮询，最大采样间隔 5.014 秒。双方在第 120 和 240 秒各续期一次。最初 300 秒的授权到期后，旧授权验签流程因过期拒绝，当前会话仍为原编号。随后管理员撤销控制端，主机下一次轮询确认会话已清空。撤销调用到该次主动轮询完成用时 6.01 毫秒，仅为本机单次观测，不能推断实际端点停止输入的延迟。

## 候选文件

相对仓库根路径。分发二进制使用编译路径映射，逐文件扫描未检出本机用户目录。初版未做路径映射的 `build/server-qa/target/` 仅留作开发期对照。

| 位置 | SHA-256 |
| --- | --- |
| `build/server-qa/dist-target/release/zephpane-server` | `66d26309cf8dec07cf6a4f5a34210995f2bad703615e529b99638f5a16e1413d` |
| `build/server-qa/dist-target/x86_64-unknown-linux-musl/release/zephpane-server` | `86f32aa04d5a574ecdea76ee90c1399ae9b184e07928d02ef21e67c6fdfa070e` |
| `build/server-qa/packages/zephpane-server-0.1.0-aarch64-apple-darwin.tar.gz` | `734ab1b4cad635c6a5db0f81fb4e7b2a83f3d9c1e7a04cfe38818d96e36dd117` |
| `build/server-qa/packages/zephpane-server-0.1.0-x86_64-unknown-linux-musl.tar.gz` | `ce0a3e27fd65a179b13346071ad07185bacabdf96ebdbfffd25c0b33c50242ce` |

## 开发机变更与复原

- 复用 `build/tools/cargo/bin/`、`build/tools/rustup/` 中已有的 Rust 1.100.0、Cargo、Clippy、rustfmt、rust-lld 和本机 C 工具链。测试复用 Node 24.18.0、Python 3.15.2、OpenSSL 4.1.1 与系统 Ruby。未向现有 Rust 安装添加目标。
- 新依赖及校验值见[依赖声明](THIRD_PARTY.md)。两个目标实际缓存的 240 个 crate 压缩包已逐个与锁文件中的 SHA-256 比对。crates.io 缓存、单独解包的 x86_64 musl 目标库和 Zig 0.15.2 位于 `build/server-tools/`。构建产物、临时证书与实例、QA 日志、交叉工具缓存及分发包位于 `build/server-qa/`。Zig 下载使用官方分发站与其列出的 Fastly 镜像，两份归档散列相同，仅保留官方源副本。
- 只设置构建子进程的 `PATH`、`CARGO_HOME`、`RUSTUP_HOME`、`CARGO_TARGET_DIR`、`TMPDIR`、编译参数和交叉工具变量。本机系统路径配置 9 项与用户 shell 配置 4 项在构建前后 SHA-256 一致。没有系统安装、常驻进程、证书导入、系统或用户 PATH 写入、Docker 或防火墙操作。
- 留存所需分发包、原始测试记录和校验清单后，可单独移走上面两个新目录，原有工具链不依赖它们。实例数据另按[停用与恢复](deploy/README.md)处理。

## 待验

真实组织身份服务、异网吞吐及硬限速、实际 Compose 与 nginx 配置、浏览器视觉和键盘与读屏体验仍需独立验证。原生端点的直连、真实 coturn 分配、跨机媒体与撤权试验另见[跨端报告](../tests/e2e/2026-12-13-trials.md)。此处的 50 轮是控制面会话竞争，不能计为双端视频模式往返。
