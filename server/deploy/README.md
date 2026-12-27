# 自建 Zephpane 账号和中继服务

自建服务用来登录、找设备和协商连接。两台电脑在同一网络时仍优先直连。单纯局域网使用可跳过本页。

## 从 Linux x64 分发包开始

准备 Python 3.9 以上、指向服务器的域名或固定 IP，以及与之匹配的 HTTPS 完整证书链和私钥。解压后在包根目录运行 `sha256sum -c SHA256SUMS`。以管理员身份运行向导，三个进程均用独立于日常账号的非 root 身份工作。首次使用需要新的实例路径，默认 `/var/lib/zephpane`。不允许和其他应用共用状态目录。

1. 放行 HTTPS 入口（示例 TCP 8443）、TURN 的 TCP 和 UDP 3478，以及中继 UDP 49160～49259。云安全组与主机防火墙都要检查。账号进程仅监听回环 TCP 7474。向导不修改防火墙或现有 Nginx 站点。
2. **选择下面一种方式**。替换公网域名、网卡 IPv4 与证书路径。静态一对一 NAT 可附加 `--external 公网IPv4`，端口要原样映射。若没有域名，把网址换为证书 IP SAN 中的真实 IP。已有 443 站点可沿用示例独立端口。
3. 按提示设置管理员密码。向导生成随机密钥、初始化账号、验证 TURN，再首次启用 `home` 节点，默认允许 8 路会话。将打印的 `zephpane://server?…` 链接发给自己的设备，在两端「登录账号」的服务器地址栏粘贴导入，核对地址与公钥后登录。链接不包含密码，不会自动授权。Windows 还需主动打开「允许本机被控」。

**使用 Docker Compose v2** 时，主机需要 Docker 和专用、未用于日常工作的 UID/GID。示例用 10001，请先核实。容器使用 Linux 主机网络。可通过 `--nginx-image` 和 `--coturn-image` 指定已经核验的镜像或摘要，入口需提供 `nginx` 与 `turnserver`。

```sh
sudo python3 deploy/setup.py up --mode compose --user 10001:10001 \
  --origin https://desk.example.com:8443 --bind 192.0.2.10 \
  --cert /etc/zephpane/fullchain.pem --key /etc/zephpane/privkey.pem
```

**使用 systemd** 时，先准备好 nginx、coturn 和专用系统账号 `zephpane`，避免占用冲突。向导仅管理本实例的三个单元，首次启动后随系统启动。安装路径应位于启动时可用且允许执行的本地文件系统。

```sh
sudo python3 deploy/setup.py up --mode systemd --user zephpane \
  --origin https://desk.example.com:8443 --bind 192.0.2.10 \
  --cert /etc/zephpane/fullchain.pem --key /etc/zephpane/privkey.pem
```

## 检查和维护

```sh
sudo python3 /var/lib/zephpane/setup.py check   # 输入密码，验证 HTTPS、登录、WebSocket 和 TURN 分配/释放
sudo python3 /var/lib/zephpane/setup.py link    # 重新显示导入链接
sudo python3 /var/lib/zephpane/setup.py status  # 查看三个进程
sudo python3 /var/lib/zephpane/setup.py down    # 停机并取消自启动，保留数据
sudo python3 /var/lib/zephpane/setup.py up      # 从原目录恢复，不重建账号
```

- 本机体检可发现证书、登录、代理与 TURN 分配故障。公网可达性请另用外网设备连接确认。若自定义了 `--root`，照向导打印的命令带上相同路径。端口冲突时在首次启动前用 `--control`、`--turn`、`--ports 起始-结束` 调整。
- 私有 CA 可用 `--ca /绝对路径/ca.pem` 供向导校验。每个客户端须另外由本地管理员为进程设置精确的 `ZP_CA_ORIGIN` 及绝对路径 `ZP_CA_FILE`，只提供公开 CA 证书。此设置不影响其他源及系统信任库。普通使用推荐公共受信证书。
- 实例下的 `store/instance` 保存数据库和签名身份。证书以副本保存在 `https/chain.pem` 和 `https/key.pem`。轮换证书时先下线，保留属主和 0400 权限更新两份文件，再启动和体检。只在可信的独占目录中运行管理脚本。备份应加密且限制读取，切勿公开实例目录、私钥、`setup.key` 或 TURN 秘密。

### 备份与恢复演练

在分发包根目录运行下列命令。备份时输入管理员密码，向导会在操作结束时注销本次临时登录。两次在线备份需间隔至少一分钟。

```sh
sudo python3 deploy/setup.py backup --root /var/lib/zephpane
```

将输出的 SQLite 快照和 SHA-256 分开保管，另存 HTTPS 证书、配置和签名身份。快照用于灾难恢复。升级失败时优先恢复上一版程序并保留当前实例数据，避免新建账号和设备信任丢失。

演练时选择全新的实例目录，按首次部署的一组参数运行 `up`，另外传入 `--root /var/lib/zephpane-recovered --from-snapshot /绝对路径/backup.sqlite --snapshot-sha256 已保存的64位小写十六进制摘要`。运行中的原实例保持不动，演练请使用独立主机或独立地址、端口和中继范围。新实例使用新公钥，重新设置管理员密码，恢复普通账号后重新登记设备。不要把演练链接发给日常设备。

### 分发桌面端更新

当前分发包的向导为新实例配置了私有下载目录。仅在需要镜像客户端更新时准备 Python 的 `cryptography` 模块。检查包内的 `deploy/publisher.pub` 与发行方提供的公钥是否一致。请只复制已签名的 `stable.json` 和对应的 `phase1-…/mac`、`phase1-…/windows`，保留目录结构。服务器无需发行私钥。

```sh
sudo python3 deploy/setup.py publish --root /var/lib/zephpane --channel /srv/zephpane-incoming
sudo python3 deploy/setup.py release-status --root /var/lib/zephpane
sudo python3 deploy/setup.py release-cleanup --root /var/lib/zephpane
```

发布先核验签名、有效期、构建号和两端文件，再原子切换清单。重复发布同一清单可安全重试。已有同号包不能替换，较旧的清单无法覆盖较新的清单。到期前可由发行方对原包重签。检查状态会重新读取两端文件并报告有效期。没有有效更新时仍可正常连接。

`release-cleanup` 默认只预览。向导切换版本时会在镜像的 `.history` 中保存上一份签名清单。当前版、上一版、缺少记录的旧包和签发后 91 天内的包全部保留。确认手边有独立回退包后，可在预览命令后加 `--remove-build <列为可清理的完整构建号>`，一次只清理一版。它会重新验证签名和文件摘要，发现额外文件或清单过期时停止，不影响已安装客户端。

设备登录并获准后，从「设置」检查更新。连接时，Mac 可以请求自己的 Windows 核对同一版本，最终安装由 Windows 向导确认。离线局域网不要求配置此服务。手工反代需完整采用 [Nginx 示例](nginx.conf.example) 的内部下载位置与代理标头，并将静态目录交给管理员写入，禁止直接对外开放。

## 手动部署与恢复

控制入口只监听显式回环地址。请使用专用的非管理员系统账号、独立的私有目录和本地 SQLite 文件系统。此版本每个状态目录只允许一个进程持锁，不能多副本共享数据库。单独运行二进制时请自行管理启动方式。

### 独立二进制或基础 Compose 模板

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

上述示例面向非 root 用户。`ZP_STORE` 是专用父目录，首次初始化在其中创建 `instance`。实际运维请把父目录移到分发包之外。初始化码位于 `$ZP_STORE/instance/setup.key`，在终端私下读取，避免进入日志、录屏、剪贴板历史或 shell 参数。重启时只运行最后一行。容器停用使用 `docker compose -f deploy/compose.yaml down`，保留绑定的状态目录。上方一键向导另行生成带 HTTPS 和 TURN 的 Compose 配置。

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

采用手动配置时，启动后由管理员在「中继节点」启用具体节点。无上报密钥时可限制并发，无法确认负载和实际流量。设置上报摘要后，受信节点或计量程序以单独的随机令牌调用 `POST /v1/report`，令牌放在 `Authorization: Bearer <token>`，不复用 TURN 共享秘密或用户令牌。

```json
{"node":"lab1","at":1797000000,"bytes":1048576,"load":1200,"healthy":true}
```

`at` 为节点实际采样的 Unix 秒，同一节点必须递增、与服务器同一 UTC 日且不早于当前时间 30 秒，不接受未来时间。`bytes` 为当日 UTC 零时以来累计的中继字节数，当天不得回退。`load` 为当前合计 kbit/s。上报超过 60 秒、健康为否或任一已启用限额达到阈值时，停止签发新凭据。`sessions` 限制并发租约数，`quota` 为每日字节上限，`kbps` 为新签发时的负载上限，后两项为 0 表示不设限。一个会话只选一个节点。凭据最长可用 120 秒，结束后在凭据到期前仍保守保留该名额。已签发的 coturn 凭据和既有分配不会通过控制面瞬时作废，端点必须及时关闭媒体，硬性流量限制和已建分配回收由 coturn 负责。此版本未包含节点读数采集器。

## 升级、恢复与回退

使用本向导创建的在线实例，同一数据库版本之间可单独更换控制服务。先结束远程会话并核实发行包来源，再从已验证的新发行包执行下列命令。摘要使用发行包内 `zephpane-server` 可执行文件对应的 SHA-256。将示例中的实例目录与程序路径换成本机路径。

```sh
sudo python3 deploy/setup.py version --root /var/lib/zephpane
control_sha256=$(awk '$2 == "zephpane-server" {print $1}' /opt/zephpane-new/SHA256SUMS)
sudo python3 deploy/setup.py upgrade --root /var/lib/zephpane \
    --binary /opt/zephpane-new/zephpane-server --binary-sha256 "$control_sha256"
sudo python3 deploy/setup.py check --root /var/lib/zephpane
# 需要退回上一个可用控制服务时执行
sudo python3 deploy/setup.py rollback --root /var/lib/zephpane
```

升级后可对照 `version` 输出和管理页的「运行程序 SHA-256」。前者检查部署目录，后者显示进程启动时的程序摘要。两者不同时先核对实例、启动时间和服务是否已重新启动。管理页的快照时间取自后台备份记录，命令行另存的备份请单独保管并定期演练恢复。

更换前先核对服务和摘要。相同版本不会重启。更换时只短暂停止控制服务，保留原有 HTTPS、TURN、实例密钥、账号和设备信任。原程序先备份数据库，新程序只执行兼容性检查，启动后核对 HTTPS 地址和公钥。检查或启动失败时自动换回原程序并复查。正常回退沿用当前数据库，避免恢复已撤销的授权。此操作不会更新实例中的运维脚本、反向代理配置或数据库结构。

- **备份。** 管理员在概览中触发 SQLite 在线备份，或停服后运行 `./zephpane-server backup`。返回的 `backup-*.sqlite` 保存在实例目录，使用 SQLite 在线备份 API 和完整性检查。快照含账号散列及设备和操作元数据，请加密保管，核对散列并按需要清理旧快照。配置、证书、TURN 秘密和实例签名私钥没有写进快照。
- **升级。** 等待会话结束，短暂停服并保留旧包与快照。核对新包来源和 SHA-256，先在独立目录演练恢复，再运行新二进制的 `upgrade`、`check`、`serve`。版本 1 到 2 的迁移先留快照，再在事务内更新。无法识别的数据库、未知未来版本和不匹配的实例类型都会拒绝打开。启动不会自动降级。
- **回退。** 数据库兼容时可在停服后切回旧包并执行检查。已跨越不兼容模式时使用旧包可读的升级前快照，在新目录恢复并核对身份和撤销状态，保留出问题的实例用于排查。绝不能直接覆盖在用数据库。
- **恢复到新目录。** 停服后把 `ZP_STATE` 指向尚不存在的新目录，执行 `./zephpane-server restore /absolute/path/backup.sqlite`。恢复程序生成独立实例签名密钥、撤销所有旧设备、删除信任和邀请、禁用旧登录并关闭节点。重新配置 HTTPS 和节点，轮换中继共享秘密。运行 `serve`，用新 `setup.key` 重设管理员。普通账号需要单独重设或重新启用组织登录，每台设备核对新实例身份并登记新密钥。恢复不能远程使旧实例已离线发放的授权失效，需停用旧实例并等待原授权自然到期。
- **管理员丢失凭据。** 在原实例停服时由部署者执行 `./zephpane-server recover`。该命令立即停用管理员旧口令、撤销管理员设备并取消所有旧邀请，生成 30 分钟有效的新初始化码。它保留其他账号与实例签名密钥。普通用户由管理员在「用户」中发起重置。
- **停用与清理。** 停止对应进程或 Compose 项目，确认专用监听已释放。保留快照及恢复说明。仅在确认无需保留后移除该实例目录和程序。代理、证书、网络准入和 coturn 的变更由部署者按原变更记录单独撤回。

## 排查与隐私

`storage` 通常需要检查文件权限、磁盘、目录是否存在及 SQLite 完整性。`busy` 可表示实例正在运行或设备已被占用。`config` 需核对端口、HTTPS 地址、配置文件权限和数据库版本。`clock` 需要检查时间回退。`403` 优先检查原始 Host、浏览器 Origin 和身份范围。`429` 可能来自认证速率、信令队列或节点限额。实例每分钟接受最多 30 次登录类请求，公开部署还应在可信代理设置按来源的速率和连接上限。

后台最多保留 2,000 条审计记录，页面显示最近 100 条。记录包含时间、动作和实例内部标识。设备别名、设备公钥和账号记录持久化在 SQLite，设备名称请避免包含敏感资料。会话内容不写审计，信令在内存中限量保留，管理端只显示设备对和状态。使用实际浏览器、代理、第三方身份服务或 coturn 时，另行核对它们各自的日志策略。
