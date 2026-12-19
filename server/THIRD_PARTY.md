# 自建服务依赖与声明

Zephpane 在 `server/` 下的原创代码、内置网页、示例和部署配置采用 Apache-2.0。服务端 workspace 没有链接端点或会话核心。第三方组件保留各自的许可与声明。源码仓库的 `LICENSES/Apache-2.0.txt` 与内部测试包中的 `LICENSE` 为项目许可全文。

## 构建输入

来源为 crates.io，依赖与传递依赖的精确版本和 SHA-256 见 [Cargo.lock](Cargo.lock)。本版锁文件 SHA-256 为 `9bf47b07afbd3439839d73b0a750e680a6b01d8cd5871a5b4a984c76392d102b`。两个目标均通过 `cargo metadata --locked --offline --filter-platform` 确认平台依赖图。锁文件还包含其他平台的条件依赖。

| 直接依赖 | 固定版本 | 用途 |
| --- | --- | --- |
| axum | 0.8.9 | HTTP 与 WebSocket |
| tokio | 1.54.2 | 异步运行时、回环监听、信号 |
| tower-http | 0.6.11 | 请求超时 |
| rusqlite | 0.44.0 | SQLite 事务、完整性检查和备份。libsqlite3-sys 0.41.0 捆绑 SQLite 3.55.0 |
| ring | 0.17.14 | Ed25519、PBKDF2、摘要和 coturn HMAC |
| openidconnect | 4.1.0 | OIDC 授权码、S256 及令牌校验 |
| reqwest | 0.12.28 | 受信 HTTPS 身份请求，禁用重定向 |
| serde、serde_json | 1.0.230、1.0.157 | 版本化 JSON |
| subtle、zeroize | 2.6.1、1.9.2 | 固定长度摘要比较与敏感内存清理 |
| base64、url | 0.22.1、2.5.9 | 二进制编码、入口地址校验 |

管理页未引用 CDN、外部字体或第三方脚本。客户端示例、Node 测试与 Python 冒烟脚本不需要 npm 或 pip 包。OpenSSL 命令仅在合成身份服务测试中生成临时证书。反向代理及 coturn 独立提供，示例不捆绑其二进制、镜像或证书。

## 交叉工具链

- 复用 Rust 1.100.0 与其 rust-lld、Clippy、rustfmt。[Linux x86_64 musl 目标标准库](https://static.rust-lang.org/dist/2026-11-12/rust-std-1.100.0-x86_64-unknown-linux-musl.tar.xz)按已安装 Rust 工具链的分发清单校验，SHA-256 为 `9d5211bc7b40195f9700a6f9133831832a32f50d0e2a2c0ae8af801e7656de5c`。
- [Zig 0.15.2 macOS arm64](https://ziglang.org/download/0.15.2/zig-aarch64-macos-0.15.2.tar.xz)仅作 C 交叉编译和归档工具。按官方分发索引校验，SHA-256 为 `3cc2bab367e185cdfb27501c4b30b1b0653c28d9f73df8dc91488e66ece5fa6b`。
- 源码中的 `deploy/package.py` 收集各目标依赖图中 239 个第三方包的许可和公开仓库元数据，保留 Rust 标准库版权、SQLite 声明及 Linux 包的 musl 与 libunwind 声明。内部包 `notices/crates.json` 包括构建依赖，不能据此推断每个包都在运行期加载。`SHA256SUMS` 覆盖包内其他文件。此处记录构建输入与声明收集情况，公开发行前仍需完成发行审查。
