# 单实例部署与恢复

控制入口只监听显式回环地址。请使用专用的非管理员系统账号、独立的私有目录和本地 SQLite 文件系统。此版本每个状态目录只允许一个进程持锁，不能多副本共享数据库。服务没有自动安装、自动启动、防火墙配置、遥测上传或官方账号依赖。

## 选择安装方式

独立二进制的步骤见[快速启动](../README.md)。生产数据请在分发包目录之外设置绝对路径 `ZP_STATE`，例如专用目录中的 `instance`。服务创建的目录权限为 0700，数据库、锁、私钥、初始化码和快照为 0600。`init` 只接受空闲的新路径。`check` 检查配置、密钥、文件权限、数据库完整性、模式版本和独占锁，请在停服时运行。在线用 `GET /healthz`。公开网络可达性、身份服务和中继连通性需要单独检查。

可选的 [Compose 配置](compose.yaml) 面向 Linux x86_64 主机。使用已校验的 Linux 分发包，进入解包根目录。镜像从 `scratch` 构建，构建上下文只允许加入本地静态可执行文件。容器使用 Linux 主机网络，控制服务自身仍限制为 `127.0.0.1:7474`。根文件系统只读，默认不自动重启。

```sh
umask 077
export ZP_UID="$(id -u)" ZP_GID="$(id -g)"
export ZP_STORE="$PWD/state"
mkdir -m 700 "$ZP_STORE"
docker compose -f deploy/compose.yaml build control
docker compose -f deploy/compose.yaml run --rm control init
docker compose -f deploy/compose.yaml run --rm control check
docker compose -f deploy/compose.yaml up control
```

上述示例面向非 root 用户。`ZP_STORE` 是专用父目录，首次初始化在其中创建 `instance`。实际运维请把父目录移到分发包之外。初始化码位于 `$ZP_STORE/instance/setup.key`，在终端私下读取，避免进入日志、录屏、剪贴板历史或 shell 参数。重启时只运行最后一行。容器停用使用 `docker compose -f deploy/compose.yaml down`，保留绑定的状态目录。尚未在实际 Docker 主机验证该模板。

## 配置 HTTPS、账号与节点

`$ZP_STATE/config.json` 可选。缺省使用本地账号和回环 HTTP。运行账号拥有该文件并设置 0600 权限。下面示例只选择 HTTPS 地址，替换域名、IP 或端口后必须与客户端实际访问的源完全一致，不能附带路径、查询或末尾斜线。默认 HTTPS 端口省略 `:443`。

```json
{"origin":"https://control.example.invalid:8443"}
```

[nginx 示例](nginx.conf.example)用同机反向代理接入，默认代理入口也限制回环。部署者应先核对端口、证书链、代理日志和防火墙范围。使用已受信任且包含目标 DNS 名或 IP SAN 的证书，不要关闭客户端校验。代理保留原始 Host 和 WebSocket 升级请求，禁用缓存及请求体落盘，避免记录令牌、信令、查询参数和内容。控制进程不信任请求传入的转发地址。主机时钟应准确。运行中若系统时间与单调时间偏差超过 5 秒，服务清空在线授权并拒绝请求，修正时钟后检查并重启。

以下展示可选字段，尖括号均需用部署者私下生成的值替换。配置重启后生效。若不使用某项可省略该字段。

```json
{
  "origin": "https://control.example.invalid:8443",
  "oidc": {
    "issuer": "https://identity.example.invalid/realm",
    "client_id": "zephpane-native",
    "private_ca": true
  },
  "nodes": [
    {
      "id": "lab1",
      "urls": [
        "turn:relay.example.invalid:3478?transport=udp",
        "turn:relay.example.invalid:3478?transport=tcp",
        "turns:relay.example.invalid:5349?transport=tcp"
      ],
      "secret": "<独立生成的至少 32 字节高熵 ASCII 共享秘密>",
      "report_hash": "<上报令牌的 SHA-256，以 Base64URL 无填充编码>"
    }
  ]
}
```

组织登录采用授权码、PKCE S256 和系统浏览器回调。身份提供方需支持同源 HTTPS 的 discovery、JWKS、授权与令牌入口，配置原生客户端回环地址 `http://127.0.0.1:<随机端口>/oidc/callback` 或其 IPv6 等价地址。支持 RS256 和 ES256。若组织要求机密客户端，可在私有 `oidc` 字段中额外设置 `client_secret`。默认 HTTPS 使用内置受信根。仅当 `private_ca=true` 时附加读取同一私有目录的 `oidc-root.pem`，不会修改系统证书信任。此文件应只包含该身份服务使用的受信 CA。未通过证书或签名校验的身份一律拒绝。首次组织登录也需要管理员邀请。OIDC 用户不会按邮箱自动关联本地账号。本地管理员恢复独立于身份提供方。

TURN 部署使用另外的 coturn 进程。`secret` 应为随机不可猜的可见 ASCII 字符串，与该节点的 `static-auth-secret` 逐字相同，并由节点启用 `use-auth-secret`。不同节点使用不同秘密。配置实际监听、转发地址与端口范围，限制目标网段和回环访问，按节点容量设置带宽、用户和总配额。TLS 节点另配匹配地址的有效证书。控制服务不会替节点开端口、签发证书或验证真实媒体路径。[可选 Compose 补充](compose.turn.yaml)要求另行提供已审查的 `ZP_COTURN_IMAGE` 镜像及 SHA-256 摘要、私有 `ZP_TURN_CONF` 绝对路径。镜像须有 `turnserver` 入口。先在部署环境核对用户、挂载、私钥、证书和端口，按需增加只读挂载。未配置这些条件时仅运行控制平面。

启动后由管理员在「中继节点」启用具体节点。无上报密钥时可限制并发，无法确认负载和实际流量。设置上报摘要后，受信节点或计量程序以单独的随机令牌调用 `POST /v1/report`，令牌放在 `Authorization: Bearer <token>`，不复用 TURN 共享秘密或用户令牌。

```json
{"node":"lab1","at":1797000000,"bytes":1048576,"load":1200,"healthy":true}
```

`at` 为节点实际采样的 Unix 秒，同一节点必须递增、与服务器同一 UTC 日且不早于当前时间 30 秒，不接受未来时间。`bytes` 为当日 UTC 零时以来累计的中继字节数，当天不得回退。`load` 为当前合计 kbit/s。上报超过 60 秒、健康为否或任一已启用限额达到阈值时，停止签发新凭据。`sessions` 限制并发租约数，`quota` 为每日字节上限，`kbps` 为新签发时的负载上限，后两项为 0 表示不设限。一个会话只选一个节点。凭据最长可用 120 秒，结束后在凭据到期前仍保守保留该名额。已签发的 coturn 凭据和既有分配不会通过控制面瞬时作废，端点必须及时关闭媒体，硬性流量限制和已建分配回收由 coturn 负责。此版本未包含节点读数采集器。

## 升级、恢复与回退

- **备份。** 管理员在概览中触发 SQLite 在线备份，或停服后运行 `./zephpane-server backup`。返回的 `backup-*.sqlite` 保存在实例目录，使用 SQLite 在线备份 API 和完整性检查。快照含账号散列及设备和操作元数据，请加密保管，核对散列并按需要清理旧快照。配置、证书、TURN 秘密和实例签名私钥没有写进快照。
- **升级。** 等待会话结束，短暂停服并保留旧包与快照。核对新包来源和 SHA-256，先在独立目录演练恢复，再运行新二进制的 `upgrade`、`check`、`serve`。版本 1 到 2 的迁移先留快照，再在事务内更新。无法识别的数据库、未知未来版本和不匹配的实例类型都会拒绝打开。启动不会自动降级。
- **回退。** 数据库兼容时可在停服后切回旧包并执行检查。已跨越不兼容模式时使用旧包可读的升级前快照，在新目录恢复并核对身份和撤销状态，保留出问题的实例用于排查。绝不能直接覆盖在用数据库。
- **恢复到新目录。** 停服后把 `ZP_STATE` 指向尚不存在的新目录，执行 `./zephpane-server restore /absolute/path/backup.sqlite`。恢复程序生成独立实例签名密钥、撤销所有旧设备、删除信任和邀请、禁用旧登录并关闭节点。重新配置 HTTPS 和节点，轮换中继共享秘密。运行 `serve`，用新 `setup.key` 重设管理员。普通账号需要单独重设或重新启用组织登录，每台设备核对新实例身份并登记新密钥。恢复不能远程使旧实例已离线发放的授权失效，需停用旧实例并等待原授权自然到期。
- **管理员丢失凭据。** 在原实例停服时由部署者执行 `./zephpane-server recover`。该命令立即停用管理员旧口令、撤销管理员设备并取消所有旧邀请，生成 30 分钟有效的新初始化码。它保留其他账号与实例签名密钥。普通用户由管理员在「用户」中发起重置。
- **停用与清理。** 停止对应进程或 Compose 项目，确认专用监听已释放。保留快照及恢复说明。仅在确认无需保留后移除该实例目录和程序。代理、证书、网络准入和 coturn 的变更由部署者按原变更记录单独撤回。

## 排查与隐私

`storage` 通常需要检查文件权限、磁盘、目录是否存在及 SQLite 完整性。`busy` 可表示实例正在运行或设备已被占用。`config` 需核对端口、HTTPS 地址、配置文件权限和数据库版本。`clock` 需要检查时间回退。`403` 优先检查原始 Host、浏览器 Origin 和身份范围。`429` 可能来自认证速率、信令队列或节点限额。实例每分钟接受最多 30 次登录类请求，公开部署还应在可信代理设置按来源的速率和连接上限。

后台最多保留 2,000 条审计记录，页面显示最近 100 条。记录包含时间、动作和实例内部标识。设备别名、设备公钥和账号记录持久化在 SQLite，设备名称请避免包含敏感资料。会话内容不写审计，信令在内存中限量保留，管理端只显示设备对和状态。使用实际浏览器、代理、第三方身份服务或 coturn 时，另行核对它们各自的日志策略。
