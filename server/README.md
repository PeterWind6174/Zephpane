# Zephpane 自建控制平面

单实例内测版。Rust、Tokio、Axum 和 SQLite 独立构建，管理页与简体中文、繁体中文、英文文案嵌在可执行文件中。开箱支持本地账号，无需连接官方域名。只有部署者配置 OIDC 后，用户主动发起组织登录才会访问选定的身份服务。

## 启动一个实例

使用独立二进制包时，先核对分发方提供的包散列。解包并进入包含 `zephpane-server` 的目录。以下命令适用于 macOS 和 Linux。

```sh
umask 077
export ZP_STATE="$PWD/data"
export ZP_LISTEN=127.0.0.1:7474
./zephpane-server init
./zephpane-server check
./zephpane-server serve
```

初次 `init` 只接受尚不存在的目录，父目录应属于运行账号。打开 [本机管理页](http://127.0.0.1:7474)，核对服务地址和实例公钥，在本机私下读取 `data/setup.key`，用 30 分钟内有效的一次性码建立管理员。管理页不保留密码和令牌。重复启动使用 `serve`。按 Control-C 或发送 SIGTERM 可退出。

默认只能在服务所在机器访问。连接其他设备前，按[部署和恢复](deploy/README.md)配置部署者控制的 HTTPS 入口和匹配域名或 IP 的受信证书。服务只接受回环监听地址。测试可用 `ZP_LISTEN=127.0.0.1:0`，按启动输出的实际端口访问，不能把 HTTP 用于跨机传输。

## 功能与边界

| 路径 | 当前行为 |
| --- | --- |
| 身份 | 管理员邀请注册、本地登录、停用、一次性恢复。可选受信 OIDC 授权码和 S256。各实例独立，组织账号按签发者和主体映射 |
| 设备 | 桌面端密码登录时绑定 Ed25519 公钥，经同一设备签名后自动登记。旧版登录保留首台以后的审批。支持按主机信任、暂停和撤销 |
| 会话 | 每台设备最多参与一个待确认或活动会话。跨账号协助要求一次码和主机批准。双方交互签名绑定公钥、媒体指纹和有效期 |
| 信令 | 签名 HTTP / WebSocket 消息与有界内存队列。示例客户端以 X25519 和 AES-GCM 加密信令。离线验证、超时和销毁由端点配合执行 |
| 中继 | 仅对已获准会话按需发自建 coturn 短凭据。节点默认关闭。可按并发、可信上报的带宽及日累计字节限制新凭据，不自动回落到官方服务 |
| 管理 | 管理员可查看设备与会话元数据、终止、撤权、配置节点限额、检查上报、清理精简审计并触发本机备份。无远程内容查看接口 |
| 运维 | 状态目录独占锁、健康检查、显式数据库迁移、私有快照、恢复时强制更换签名密钥与设备凭据 |

桌面端通过本服务建立账号会话，自行完成 WebRTC 媒体和输入协商。控制服务和 Node 样例不传输桌面内容。纯局域网配对由端点独立处理。登录前若设备时差较小，桌面端可用[签名时间证明](API.md#桌面端登录前核时)核对授权期限，不改变系统时钟。节点用量依赖配置的上报，缺少报告时显示未知。自建节点实际吞吐、外网 TURN/TLS 和流量整形仍需在目标网络验证。

## 验证与构建

解包后可运行以下合成数据检查。它在新临时目录先后启动两个不同回环实例，验证登录、邀请重用、角色限制、停用、备份和恢复，退出后清理测试目录。仅依赖 Python 3 标准库。运行中的真实实例不会被复用。

```sh
python3 -B deploy/smoke.py ./zephpane-server --workdir .
```

源代码在 `server/` 独立 Cargo workspace，许可证为 Apache-2.0，使用自身 `Cargo.lock`。不依赖桌面代码、仓库根 Cargo workspace 或 Qt。源码目录下执行下列命令。

```sh
cargo build --locked --release
cargo test --locked --offline
```

完整仓库内可用 `deploy/qa.sh --fetch` 从 crates.io 为当前平台按锁文件准备依赖，再运行格式检查、Clippy、Rust 单元测试、发布构建、Node 集成测试及 Python 冒烟。之后直接运行 `deploy/qa.sh` 使用离线缓存。脚本复用项目的 Rust 1.100.0，需有 Node 24、Python 3、OpenSSL 命令及 C 工具链。测试只使用合成账号、临时私有证书和回环端口。新缓存和产物位于仓库的 `build/server-tools/` 与 `build/server-qa/`，只在进程内修改环境。

另有按真实时间持续约 310 秒的独立测试，验证跨两次续期、最初授权自然过期和随后撤销。完成上述构建后在源码的 `server/` 目录运行。

```sh
ZP_TEST_BINARY="$PWD/../build/server-qa/dist-target/release/zephpane-server" node --test tests/renewal.mjs
```

Apple Silicon 开发机交叉构建 Linux x86_64 时，`deploy/build-linux-macos.sh --fetch` 从官方归档按散列取得相同版本的 musl 标准库和 Zig 0.15.2，保持现有 rustup 安装不变。产物位于 `build/server-qa/dist-target/x86_64-unknown-linux-musl/release/zephpane-server`。脚本同时检查 ELF 架构、解释器与动态依赖。两个目标完成后，用 Python 3.11 以上执行 `python3 -B deploy/package.py` 生成带依赖声明和校验清单的内部测试包。要保留上一个同版本测试包，可用 `--output` 指定新目录。

[客户端协议及示例](API.md) · [部署、升级与回退](deploy/README.md) · [依赖和第三方声明](THIRD_PARTY.md)
