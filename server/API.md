# 控制面协议 v1

[Node 24 客户端](examples/client.mjs)只依赖标准库，展示验签、端点密钥交换与信令加密。源码仓库的 `tests/control.test.mjs` 覆盖两个独立设备及临时协助者。示例只在内存里持有私钥。正式客户端需使用系统凭据存储，并在可信界面核对实例和首次设备公钥。

## 最短接入流程

1. 通过部署者的 HTTPS 入口读取 `GET /v1/info`。首次由用户核对 `public_key`，后续固定该实例公钥。`instance` 是其原始 32 字节的 SHA-256，`boot` 每次服务启动更换。实例身份变化时停止接入并重新确认。`GET /healthz` 只检查服务时钟与 SQLite 可读性。
2. 桌面应用先在本机生成或恢复 Ed25519 设备密钥。若实例声明 `personal_devices:true`，向 `POST /v1/login` 同时提交设备公钥，使用返回的专用令牌签名登记。该令牌只可登记指定公钥一次，120 秒有效，没有管理权限。同账号登记直接激活，包括此前待审批的同一把钥匙。已撤销的钥匙仍会被拒绝，暂停设置保持原样。未携带公钥的旧版登录保留首台激活、后续审批的规则。
3. 双方每 5 秒发送签名 `poll`。控制端发送 `connect`，主机核对设备签名、公钥、现场接入状态和具体权限，再发送 `accept`。双方复核服务端签名、对方持钥证明和新协商的 DTLS 指纹，才开放获准的通道。
4. 在授权到期前主动 `renew` 并切换到新 `grant`。授权失效、收到撤销或结束事件时，端点立即停止对应的媒体、输入和传输，释放按键。丢失心跳后不得重放旧动作。`end` 会销毁整条会话。

```js
import {call, discover, Device} from './examples/client.mjs';

// 两端各自执行。origin、pinnedKey 和 credentials 由调用方提供。
const info = await discover(origin, pinnedKey);
const device = new Device(info, displayName);
const account = await call(origin, '/v1/login', info.personal_devices
  ? {...credentials, device_key: device.key} : credentials);
const registration = await device.enroll(account);
if (registration.state === 'pending') {
  // 已有设备先由人核对 pending 记录中的 public_key。
  await trustedDevice.command({op: 'approve', device: registration.device});
  await device.enroll(account);
}
```

```js
// 两端已获授权，各自 fingerprint 取自本次新连接的真实 DTLS 证书。
const request = await viewer.connect(host.id, ['desktop', 'input'], viewerFingerprint);
const incoming = (await host.poll()).session;
// 主机核对 incoming.request、来源和权限。下例只允许观看。
await host.accept(incoming.id, ['desktop'], hostFingerprint);
const active = (await viewer.poll()).session;
await viewer.signal(active, 'offer', 1, localOffer);
const received = (await host.poll()).session;
const messages = host.receive(received);
// 将解密后的描述交给 WebRTC，先核对对端指纹，处理成功再确认。
await host.command({op: 'ack', session: request.session, sequence: messages.at(-1).sequence});
await viewer.command({op: 'end', session: request.session});
```

## 桌面端登录前核时

固定实例公钥并核对 `origin` 与 `instance` 后，若 `GET /v1/info` 有 `time_proof:true`，桌面端在发送账号口令前用密码学随机源生成一次性 32 字节挑战。调用 `POST /v1/time`，不带令牌，请求仅含 `{"nonce":"…"}`，使用无填充 URL 安全 Base64，整个请求体最多 128 字节。单实例每分钟最多签发 120 份，与登录限流独立。

响应为下文定义的服务端签名。载荷仅有 `v=1`、`kind=time`、`issued`（服务端 Unix 秒）、原样的 `nonce`、`instance`、`boot` 和 `origin`。客户端逐项验签比对，往返超过 2 秒、前后两次服务端读数相差超过 5 秒或与设备初始时间相差超过 30 秒均停止。核验失败后禁止降级。旧服务未声明此功能时，继续检查时差不超过 5 秒，不做修正。Node 示例沿用本机时间。

桌面端只在本次连接内把请求发出时刻与签名时间的下一整秒绑定。按单调时钟推算到期，允许提早结束，不把传输耗时加进授权期。运行中本地时钟与单调计时相差达 5 秒立即停用，恢复时需重新登录。时间证明没有授权作用，不能代替设备或会话凭证。

## 账号与管理

请求使用 UTF-8 JSON 和 `Content-Type: application/json`。上限 48 KiB。所有时间为 Unix 秒，二进制字段默认 Base64URL 无填充。端口、路径或凭据不放在查询字符串里。受保护的账号调用使用 `Authorization: Bearer <token>`，令牌 900 秒有效，服务只在内存保留摘要。以下为 `POST /v1/` 下的相对路径。

| 相对路径 | 参数与结果 |
| --- | --- |
| `setup` | `login,password,code`，其中 `code` 来自私有的 `setup.key`。成功即失效，返回账号令牌 |
| `login` | `login,password`，桌面登记另附 `device_key`（32 字节 Ed25519 公钥）。用户名为 3～48 位 ASCII 字母、数字、点、下划线或短横线，统一小写并保留 `oidc-` 前缀给组织账号。密码 12～256 个字符 |
| `register`、`reset` | `login,password,code`。注册邀请和指定账号恢复码相互隔离，15 分钟有效且只能用一次 |
| `oidc/start` | 本机客户端先监听随机空闲回环端口，传 `redirect_uri`，仅接受 `http://127.0.0.1:<端口>/oidc/callback` 或 `[::1]`，端口 1024～65535。返回 `url,state,verifier,expires`。仅将 `url` 交给系统浏览器，私下保存其余字段 |
| `oidc/finish` | 核对本次系统浏览器回调的 `state` 后提交 `code,state,verifier`。新主体另传 `invite`。服务用 S256 兑换授权码，核对签名、签发者、受众、授权方、有效期、签发时间、nonce 和可用的访问令牌摘要。180 秒单次事务，失败后重新发起 |
| `logout` | 账号令牌和 `{}`，注销这一枚网页或账号令牌。客户端退出设备时还要执行设备 `logoff` 并删除本地授权 |
| `enroll` | 账号令牌和下节定义的签名封包。`command` 为 `{op:"enroll",account:SHA256(token),public_key,name}`，公钥 32 字节，名称最多 80 字节。这里不发 `device,grant` |
| `admin` | 管理员令牌和如下操作对象，普通用户拒绝访问 |

管理操作以 `op` 区分。`overview` 返回用户、设备、会话、待用邀请、节点和最新 100 条审计元数据。管理员可从 `runtime` 查看控制服务启动时间 `started`、启动时可执行文件的 `sha256`（无法读取时为 `null`）、数据库版本 `schema` 以及审计中最近一次后台快照的时间 `admin_snapshot`。清空审计后无法据此判断磁盘上是否有可恢复的备份。

`connection_times` 仅在管理员概览提供。控制服务用单调时钟汇总最近 128 次已结束请求（`ended`），包括未接受的请求。`accept` 从请求建立算到用户或设备接受，含人工等待。`exchange` 从接受算到首次有效入队的 offer 收到对侧 answer。每段按独立的有效样本数 `count` 计算最近秩 `median_ms` 与 `p95_ms`，没有样本时省略时间。样本仅驻内存，不含身份和内容，重启或清空审计即清除。仅局域网直连的会话不经过该服务。首帧、ICE 实际路径和操作延迟由客户端本地显示。

`invite` 返回一次性码，`cancel_invite` 需要 `id`。`disable`、`reset`、`enable_oidc` 需要 `user`。重置会立即停用账号并撤销旧设备，然后签发恢复码。`revoke` 需要 `device`，`end` 需要 `session`。`node` 需要 `id` 与 `limits:{enabled,sessions,kbps,quota}`。`backup` 返回私有目录中的文件名与服务端时间 `created`。`clear_audit` 清空记录并写入本次清理事件。

## 设备证据

每次 `POST /v1/device` 和每个 `/v1/ws` 文本帧都独立签名。消息为 `{payload,signature}`，其中 `payload` 是下述原始 JSON 字节的 Base64URL 编码，`signature` 为 Ed25519 签名的 Base64URL 编码。签名输入为 ASCII `ZP-DEVICE-V1`、一个零字节、原始 JSON 字节。验签时解码收到的 `payload`，不要重新序列化。每次新请求使用不同的 18 字节随机 `nonce`，`at` 与服务器相差不超过 30 秒。

```json
{
  "v": 1,
  "instance": "<instance>",
  "boot": "<boot>",
  "at": 1797000000,
  "nonce": "<random>",
  "device": "<device-id>",
  "grant": "<current-grant-id>",
  "command": {"op": "poll"}
}
```

登记成功或 `renew` 返回 `device,grant,expires,renew_until,authorization`。签名 `authorization` 使用相同封包格式，域改为 `ZP-SERVER-V1`，签发者为已固定的实例公钥。设备凭证包含 `v,kind=device,instance,user,device,public_key,grant,issued,expires`。必须验证签名、实例、用途、公钥、撤销记录、可信时钟和到期时间。授权最长 300 秒，在线续期立即替换旧编号，首次登记后 24 小时必须重新认证。授权过期后无法续期。服务重启清除在线令牌与会话。

| 设备操作 | 参数和限制 |
| --- | --- |
| `poll` | 返回当前用户设备目录、可申请节点及当前 `session`。`assist_active` 仅说明请求设备自己是否还有有效的单次协助码。旧实例可缺少此字段。同一设备 25 秒无有效活动则释放会话。WebSocket 15 秒未收到有效签名请求会关闭 |
| `approve`、`revoke` | `device` 必须属于同账号。被撤销公钥不能重新登记 |
| `trust` | `viewer,scopes`。主机为同账号控制端预先保存允许范围，空数组撤回。变更会结束当前对应会话。`trusted` 只用于提示，主机仍需签名确认 |
| `pause`、`logoff` | `pause` 需要 `paused`，暂停接入会结束会话。`logoff` 无额外参数，清除本设备短授权、邀请码和会话 |
| `assist`、`cancel_assist` | `assist` 需要非空 `scopes`。生成 5 分钟有效的 `host,code`，旧码失效。`cancel_assist` 立即作废。连接请求进入待批准状态时双方的协助码均作废，拒绝和撤回都不会恢复。临时协助禁用所有 `agent.*` 权限 |
| `connect` | `host,scopes,fingerprint,key_exchange`，跨账号必须加 `code`。`fingerprint` 为本次 DTLS 证书 SHA-256 的原始 32 字节编码，`key_exchange` 为临时 X25519 公钥。返回 `session` 并锁定双方，待确认 60 秒。占用冲突返回 409 |
| `accept` | `session,scopes,fingerprint,key_exchange`，仅主机可发。权限仅能缩小。主机拒绝、超时或任一方 `end` 均清理整条会话 |
| `signal` | `session,kind,sequence,data`。方向各自从 1 递增，`kind` 仅允许 `offer,answer,ice`。`data` 解码后 29～16384 字节。双方确认前不能发送。每方向最多排队 16 条 |
| `ack` | `session,sequence`。确认收到并处理至该序号的全部消息。队列位于内存，结束会话即丢弃 |
| `relay` | `session,node`。限活跃会话成员，返回选定自建节点的 `urls,username,credential,expires`。最长 120 秒，受双方较早到期时间限制。当前一个会话只选一个节点 |
| `end` | `session`。仅双方或管理员可结束。重新建立必须经过新的握手 |

可申请的权限为 `desktop fusion input launch agent.query agent.capture agent.input agent.background agent.connect clipboard.text clipboard.image clipboard.file file.send file.receive tcp audio layout`。只传本次所需子集。需要设备管理时由已有受信设备或管理员走独立接口。

`poll.session` 返回双方原始签名请求 `request,answer`、对侧凭证 `peer`、信号队列 `signals` 和会话凭证 `authorization`。待批准时 `authorization` 为空。会话凭证绑定实例、会话号、双方设备与当前授权编号、权限、临时标志、媒体指纹，以及两份请求 `payload` 字符串的 SHA-256。到期上限为双方授权中较早的时间。示例 `Device.validate` 校验这些关联，正式端点还应比对实际 WebRTC 描述中的每个媒体指纹，验证接入策略、私钥持有和现场授权，并在离线时应用已知撤销和较早到期限制。

示例用已签名的临时 X25519 密钥求共享秘密。每个方向用 HKDF-SHA256 派生 32 字节密钥，盐为原始会话号，信息为 `ZP-SIGNAL-V1`、零字节、实例 ID、零字节、发送设备 ID 的 UTF-8 字节。AES-256-GCM 附加数据为紧凑 JSON 数组 `[session,kind,sequence]`。`data` 依次拼接 12 字节随机 nonce、密文和 16 字节验证标签。服务器只检查队列、大小、权限和签名，无法证明客户端按约定加密。不得将明文内容传入信令字段。

WebSocket 响应可能穿插 `{"event":"changed"}` 或 `{"event":"invalidated"}`。前者要求立即复查状态，后者要求停用当前授权。收到 `session:null` 立即释放旧会话。HTTP 错误使用 `{"error":"…"}` 或传输层错误状态。400 为格式错误，401 为凭据失效或重放，403 为权限不足，404 为目标不可用，409 为占用或序号冲突，429 为配额或速率限制，503 为时钟或服务异常。
