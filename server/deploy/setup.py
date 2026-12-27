#!/usr/bin/env python3
"""One Linux instance. Configuration, state, TLS keys and logs never enter an image."""
import argparse
import fcntl
import getpass
import hashlib
import http.client
import ipaddress
import json
import os
from pathlib import Path
import pwd
import re
import secrets
import shutil
import socket
import ssl
import subprocess
import sys
import time
from urllib.parse import urlsplit

from diagnose import Endpoint, require
from releases import cleanup as release_cleanup, publish, regular, status as release_status
from upgrade import installed, replace

HERE = Path(__file__).resolve().parent
COMPONENTS = ("control", "https", "turn")


def run(*cmd, **opts):
    subprocess.run(cmd, check=True, timeout=opts.pop("timeout", 45), **opts)


def write(path, text, mode=0o600, owner=None):
    with path.open("x") as f:
        f.write(text)
        os.fchmod(f.fileno(), mode)
        if owner:
            os.fchown(f.fileno(), *owner)


def as_service(user):
    match = re.fullmatch(r"([1-9][0-9]{0,8}):([1-9][0-9]{0,8})", user)
    if match:
        return int(match[1]), int(match[2])
    entry = pwd.getpwnam(user)
    require(entry.pw_uid and entry.pw_gid, "请指定独立的非 root 服务用户")
    return entry.pw_uid, entry.pw_gid


def validate(root, args):
    require(args.origin and args.cert and args.key and args.bind, "首次 up 需要 --origin --cert --key --bind")
    u = urlsplit(args.origin)
    host = u.hostname or ""
    require(re.fullmatch(r"[a-z0-9](?:[a-z0-9.-]{0,230}[a-z0-9])?", host) and ".." not in host
            and args.origin == "https://" + host + (f":{u.port}" if u.port and u.port != 443 else "")
            and len(args.origin) <= 240, "请填写规范的 HTTPS 域名或 IPv4 地址，省略默认端口与末尾斜线")
    bind = ipaddress.IPv4Address(args.bind)
    require(not (bind.is_unspecified or bind.is_multicast), "--bind 必须是本机网卡地址")
    if args.external:
        external = ipaddress.IPv4Address(args.external)
        require(external.is_global and not external.is_multicast and not bind.is_loopback,
                "NAT 外部地址需要有效的公网 IPv4")
    limits = [int(n) for n in args.ports.split("-")]
    require(len(limits) == 2 and 1024 <= limits[0] <= limits[1] <= 65535, "请填写合法 UDP 端口段")
    ports = {u.port or 443, args.control, args.turn}
    require(len(ports) == 3 and min(args.turn, args.control) >= 1024 and max(ports) <= 65535
            and not any(limits[0] <= p <= limits[1] for p in ports), "检查端口范围或冲突")
    for ip, port, kind in (("127.0.0.1", args.control, socket.SOCK_STREAM),
                           (args.bind, u.port or 443, socket.SOCK_STREAM),
                           (args.bind, args.turn, socket.SOCK_DGRAM),
                           (args.bind, args.turn, socket.SOCK_STREAM)):
        with socket.socket(socket.AF_INET, kind) as sock:
            sock.bind((ip, port))
    ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER).load_cert_chain(args.cert, args.key)
    if args.ca:
        ssl.create_default_context(cafile=args.ca)
    require(re.fullmatch(r"[A-Za-z0-9._-]{3,48}", args.admin or "admin")
            and not (args.admin or "").lower().startswith("oidc-"), "管理员名称需要 3～48 位英文、数字、点或横线")
    if args.mode == "systemd":
        require(not args.user[0].isdigit(), "systemd 模式请指定现有非 root 服务账号名")
        require(shutil.which("systemctl") and Path("/run/systemd/system").exists(), "需要 systemd")
        for tool in [args.nginx, args.coturn]:
            path = Path(tool)
            require(path.is_absolute() and re.fullmatch(r"/[a-zA-Z0-9./_-]+", str(path))
                    and path.is_file() and path.stat().st_uid == 0 and not path.stat().st_mode & 0o022
                    and os.access(path, os.X_OK), "需要管理员安装并维护的 nginx、turnserver 可执行文件")
    else:
        run("docker", "compose", "version")
        for image in [args.nginx_image, args.coturn_image]:
            require(re.fullmatch(r"[\w:/@.-]+", image), "镜像名无效")
    return host, u.port or 443, limits


def nginx(host, bind, port, control, path):
    return f"""worker_processes 1;
pid /tmp/zephpane.nginx.pid;
error_log stderr warn;
events {{ worker_connections 1024; }}
http {{
    access_log off;
    server_tokens off;
    client_body_temp_path /tmp/body;
    proxy_temp_path /tmp/proxy;
    fastcgi_temp_path /tmp/fastcgi;
    scgi_temp_path /tmp/scgi;
    uwsgi_temp_path /tmp/uwsgi;
    map $http_upgrade $connection_upgrade {{ default upgrade; '' close; }}
    server {{
        listen {bind}:{port} ssl;
        server_name {host};
        ssl_certificate {path}/chain.pem;
        ssl_certificate_key {path}/key.pem;
        ssl_protocols TLSv1.2 TLSv1.3;
        client_max_body_size 48k;
        client_body_buffer_size 64k;
        client_body_timeout 10s;
        location ^~ /_zephpane-release/ {{
            internal;
            alias {path}/releases/;
            disable_symlinks on;
            add_header Cache-Control "private, no-store";
            default_type application/octet-stream;
            limit_except GET {{ deny all; }}
        }}
        location / {{
            proxy_pass http://127.0.0.1:{control};
            proxy_http_version 1.1;
            proxy_buffering off;
            proxy_request_buffering off;
            proxy_cache off;
            proxy_set_header Host $http_host;
            proxy_set_header X-Zephpane-Mirror 1;
            proxy_set_header Upgrade $http_upgrade;
            proxy_set_header Connection $connection_upgrade;
            proxy_set_header X-Forwarded-Proto https;
            proxy_read_timeout 60s;
        }}
    }}
}}
"""


def turn(host, args, limits, secret):
    options = [
        "listening-ip=" + args.bind, "relay-ip=" + args.bind, f"listening-port={args.turn}",
        f"min-port={limits[0]}", f"max-port={limits[1]}", "realm=" + host, "fingerprint",
        "use-auth-secret", "static-auth-secret=" + secret, "no-tls", "no-dtls", "no-multicast-peers",
        "no-cli", "no-tcp-relay", "no-software-attribute", "user-quota=6", "total-quota=64",
        "max-allocate-lifetime=120", "relay-threads=2", "pidfile=/tmp/zephpane.turn.pid",
        "log-file=stdout", "no-rfc5780",
    ]
    if args.external:
        options.append(f"external-ip={args.external}/{args.bind}")
    for network in ("0.0.0.0/8", "10.0.0.0/8", "100.64.0.0/10", "127.0.0.0/8", "169.254.0.0/16",
                    "172.16.0.0/12", "192.168.0.0/16", "198.18.0.0/15", "224.0.0.0/3"):
        block = ipaddress.ip_network(network)
        options.append(f"denied-peer-ip={block.network_address}-{block.broadcast_address}")
    return "\n".join(options) + "\n"


def compose(root, cfg, args):
    def service(image, entry, command, binds, variables=None, low_port=False):
        return dict(image=image, entrypoint=[entry], command=command,
                    user=f"{cfg['uid']}:{cfg['gid']}", network_mode="host", read_only=True,
                    security_opt=["no-new-privileges:true"], cap_drop=["ALL"],
                    cap_add=["NET_BIND_SERVICE"] if low_port else [],
                    restart="unless-stopped", tmpfs=["/tmp:rw,noexec,nosuid,nodev,size=16m"],
                    environment=variables or {},
                    volumes=[dict(type="bind", source=str(root / src), target=dst, read_only=ro,
                                  bind={"create_host_path": False}) for src, dst, ro in binds])
    # The control binary is the distributed static Linux executable, mounted read-only.
    return {"services": {
        "control": service(args.nginx_image, "/zephpane-server", ["serve"],
                           [("zephpane-server", "/zephpane-server", True), ("store", "/store", False)],
                           {"ZP_STATE": "/store/instance", "ZP_LISTEN": f"127.0.0.1:{cfg['control']}"}),
        "https": service(args.nginx_image, "nginx",
                         ["-e", "stderr", "-c", "/https/nginx.conf", "-g", "daemon off;"],
                         [("https", "/https", True)], low_port=cfg["port"] < 1024),
        "turn": service(args.coturn_image, "turnserver", ["-c", "/turn/turnserver.conf"],
                        [("turn", "/turn", True)]),
    }}


def units(root, cfg, args):
    commands = {
        "control": f"{root}/zephpane-server serve",
        "https": f'{args.nginx} -e stderr -c {root}/https/nginx.conf -g "daemon off;"',
        "turn": f"{args.coturn} -c {root}/turn/turnserver.conf",
    }
    for name, command in commands.items():
        private = {"control": "store", "https": "https", "turn": "turn"}
        hidden = " ".join(str(root / p) for k, p in private.items() if k != name)
        bind_cap = "CAP_NET_BIND_SERVICE" if name == "https" and cfg["port"] < 1024 else ""
        extra = ""
        if name == "control":
            extra = (f"Environment=ZP_STATE={root}/store/instance ZP_LISTEN=127.0.0.1:{cfg['control']}\n"
                     f"ReadWritePaths={root}/store")
        write(root / f"{cfg['project']}-{name}.service", f"""[Unit]
Description=Zephpane {name}
After=network-online.target
Wants=network-online.target
[Service]
User={cfg['uid']}
Group={cfg['gid']}
UMask=0077
WorkingDirectory={root}
ExecStart={command}
Restart=on-failure
RestartSec=3
NoNewPrivileges=true
CapabilityBoundingSet={bind_cap}
AmbientCapabilities={bind_cap}
PrivateTmp=true
PrivateDevices=true
ProtectSystem=strict
ProtectHome=true
ProtectKernelTunables=true
ProtectKernelModules=true
ProtectControlGroups=true
RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX AF_NETLINK
InaccessiblePaths={hidden}
{extra}
[Install]
WantedBy=multi-user.target
""", mode=0o644)


def snapshot_digest(path, copy=None):
    digest = hashlib.sha256()
    with regular(path) as source:
        require(not os.fstat(source.fileno()).st_mode & 0o077, "备份需为私有文件（0600）")
        first = source.read(16)
        require(first == b"SQLite format 3\0", "需要 Zephpane 的 SQLite 快照")
        block = first
        while block:
            digest.update(block)
            if copy:
                copy.write(block)
            block = source.read(1 << 20)
    return digest.hexdigest()


def backup(root, cfg, args):
    ep = Endpoint(root, cfg)
    require(not ep.inspect()["setup"], "需先完成管理员初始化")
    account = args.admin or cfg["admin"]
    password = (sys.stdin.readline().rstrip("\r\n") if args.password_stdin
                else getpass.getpass(f"请输入 {account} 的管理员密码 "))
    with ep.login(account, password) as token:
        name = ep.request("/v1/admin", {"op": "backup"}, token=token, timeout=40)["file"]
    require(re.fullmatch(r"backup-\d+-[A-Za-z0-9_-]+\.sqlite", name), "快照文件名异常")
    path = root / "store" / "instance" / name
    print("快照已保存", path)
    print("SHA-256", snapshot_digest(path))
    print("请私下保管快照和校验值。灾难恢复使用新目录和新公钥，设备需重新登记。")


def initialize(root, binary, state, owner, args):
    command = ["init"]
    seed = root / "restore.sqlite"
    created = False
    try:
        if args.from_snapshot:
            with seed.open("xb") as dst:
                created = True
                require(snapshot_digest(args.from_snapshot, dst) == args.snapshot_sha256,
                        "快照 SHA-256 不匹配")
                os.fchown(dst.fileno(), *owner)
                os.fchmod(dst.fileno(), 0o400)
            command = ["restore", seed]
        run(root / binary.name, *command, user=owner[0], group=owner[1], extra_groups=[], cwd=root,
            stdout=subprocess.DEVNULL, env={"ZP_STATE": str(state), "ZP_LISTEN": f"127.0.0.1:{args.control}"})
    finally:
        if created:
            seed.unlink(missing_ok=True)


def create(root, args):
    host, port, limits = validate(root, args)
    uid, gid = as_service(args.user)
    owner = uid, gid
    cfg = dict(uid=uid, gid=gid, origin=args.origin, port=port, control=args.control, turn=args.turn,
               bind=args.bind, mode=args.mode, runtime=args.runtime, admin=args.admin or "admin",
               project="zephpane-" + hashlib.sha256(str(root).encode()).hexdigest()[:12])
    binary = HERE.parent / "zephpane-server"
    require(binary.is_file(), "请从解压后的 Linux x64 分发包运行")
    root.mkdir(mode=0o700)
    for sub in ("store", "turn", "https"):
        (root / sub).mkdir(mode=0o700)
    for name in ("setup.py", "diagnose.py", "releases.py", "publisher.pub", "upgrade.py"):
        write(root / name, (HERE / name).read_text())
    shutil.copyfile(binary, root / binary.name)
    (root / binary.name).chmod(0o555)
    state = root / "store" / "instance"
    secret = secrets.token_urlsafe(48)
    if args.ca:
        write(root / "ca.pem", Path(args.ca).read_text())
    for source, name in [(args.cert, "chain.pem"), (args.key, "key.pem")]:
        write(root / "https" / name, Path(source).read_text(), 0o400, owner)
    path = str(root / "https") if args.mode == "systemd" else "/https"
    write(root / "https/nginx.conf", nginx(host, args.bind, port, args.control, path), 0o400, owner)
    write(root / "turn/turnserver.conf", turn(host, args, limits, secret), 0o400, owner)
    # Only the operator may replace a release folder or the proxy config.
    os.chown(root / "https", 0, gid)
    (root / "https").chmod(0o550)
    os.chown(root / "turn", *owner)
    (root / "turn").chmod(0o500)
    if args.mode == "systemd":
        units(root, cfg, args)
    else:
        write(root / "compose.json", json.dumps(compose(root, cfg, args), indent=2))
    os.chown(root / "store", *owner)
    root.chmod(0o711)
    initialize(root, binary, state, owner, args)
    node = dict(id="home", secret=secret,
                urls=[f"turn:{host}:{args.turn}?transport={t}" for t in ("udp", "tcp")])
    write(state / "config.json", json.dumps(dict(origin=args.origin, nodes=[node])), owner=owner)
    write(root / "bootstrap-node", "home")
    write(root / "instance.json", json.dumps(cfg, indent=2))
    return cfg


def manage(root, cfg, action):
    if cfg["mode"] == "compose":
        cmd = ["docker", "compose", "--project-name", cfg["project"], "-f", root / "compose.json"]
        run(*cmd, *{"up": ["up", "-d"], "down": ["down"], "status": ["ps"]}[action],
            timeout=150, cwd=root)
        return
    dest = Path("/run/systemd/system" if cfg["runtime"] else "/etc/systemd/system")
    files = [dest / f"{cfg['project']}-{name}.service" for name in COMPONENTS]
    existing = []
    for unit in files:
        if unit.exists() or unit.is_symlink():
            require(unit.is_symlink() and unit.readlink() == root / unit.name,
                    f"已有同名服务，拒绝覆盖 {unit.name}")
            existing.append(unit.name)
    names = [f.name for f in files]
    if action == "status":
        run("systemctl", "is-active", *names)
    elif action == "up":
        for unit in files:
            if unit.name not in existing:
                unit.symlink_to(root / unit.name)
        run("systemctl", "daemon-reload")
        if not cfg["runtime"]:
            run("systemctl", "enable", *names)
        run("systemctl", "start", *names)
    elif existing:
        run("systemctl", "stop", *existing)
        if not cfg["runtime"]:
            run("systemctl", "disable", *existing)
        for f in files:
            if f.is_symlink() and f.readlink() == root / f.name:
                f.unlink()
        run("systemctl", "daemon-reload")


def main():
    p = argparse.ArgumentParser(description="Zephpane 单机 HTTPS + 账号 + TURN 向导（Linux x64）")
    p.add_argument("action", choices=["up", "down", "check", "link", "status",
                                      "backup", "publish", "release-status", "version",
                                      "upgrade", "rollback", "release-cleanup"])
    p.add_argument("--binary", type=Path, help="新版 Linux 控制程序的绝对路径")
    p.add_argument("--binary-sha256", help="已核验来源的 zephpane-server 预期 SHA-256")
    p.add_argument("--channel", type=Path, help="publish 的已签名发行目录（绝对路径）")
    p.add_argument("--remove-build", help="release-cleanup 只移除指定的过期构建，省略时仅预览")
    p.add_argument("--from-snapshot", type=Path, help="仅在新目录中恢复，重置密钥及授权")
    p.add_argument("--snapshot-sha256", help="备份时记录的 SHA-256")
    p.add_argument("--root", type=Path, default=Path("/var/lib/zephpane"))
    p.add_argument("--mode", choices=["systemd", "compose"], default="systemd")
    p.add_argument("--user", default="zephpane", help="专用非 root 用户名或 UID:GID")
    p.add_argument("--origin", help="例如 https://desk.example.com:8443")
    p.add_argument("--bind", help="本机服务网卡 IPv4")
    p.add_argument("--external", help="静态 1:1 NAT 的公网 IPv4")
    p.add_argument("--cert", help="HTTPS 完整证书链")
    p.add_argument("--key", help="HTTPS 私钥")
    p.add_argument("--ca", help="仅本实例体检使用的私有 CA")
    p.add_argument("--control", type=int, default=7474)
    p.add_argument("--turn", type=int, default=3478)
    p.add_argument("--ports", default="49160-49259", help="TURN UDP 中继端口段")
    p.add_argument("--admin", help="首次设置的管理员或体检账号")
    p.add_argument("--password-stdin", action="store_true", help="从安全管道读取一行密码")
    p.add_argument("--nginx", default=shutil.which("nginx") or "/usr/sbin/nginx")
    p.add_argument("--coturn", default=shutil.which("turnserver") or "/usr/bin/turnserver")
    p.add_argument("--nginx-image", default="nginx:stable-alpine")
    p.add_argument("--coturn-image", default="coturn/coturn:latest")
    p.add_argument("--runtime", action="store_true", help="仅为隔离验证创建临时 systemd 单元")
    args = p.parse_args()
    root = args.root
    require(bool(args.user), "请指定服务账号")
    os.umask(0o077)
    require(os.geteuid() == 0, "请在 Linux 主机上以管理员运行，服务以非 root 用户启动")
    require(re.fullmatch(r"/[a-zA-Z0-9_./-]+", str(root)) and root == root.resolve()
            and root != Path("/") and not root.is_symlink(), "实例路径需为绝对路径，不含空格或链接")
    for path in (root.parent, *root.parent.parents):
        require(path.stat().st_uid == 0 and not path.stat().st_mode & 0o022, "实例上级目录必须由管理员管理")
    require(not root.exists() or (root.stat().st_uid == 0 and not root.stat().st_mode & 0o022),
            "实例目录权限异常")
    fresh = not root.exists()
    require((args.action == "publish") == bool(args.channel), "publish 需要 --channel 发行目录")
    require(args.remove_build is None or (args.action == "release-cleanup" and
            re.fullmatch(r"phase1-[a-f0-9]{12}", args.remove_build)), "请为 release-cleanup 指定完整构建号")
    require((args.action == "upgrade") == (args.binary is not None) ==
            (args.binary_sha256 is not None), "仅 upgrade 使用 --binary 和 --binary-sha256，二者均需指定")
    if args.from_snapshot or args.snapshot_sha256:
        require(fresh and args.action == "up" and args.from_snapshot and
                re.fullmatch(r"[a-f0-9]{64}", args.snapshot_sha256 or ""),
                "仅允许在新的 --root 下用 up --from-snapshot 路径 --snapshot-sha256 摘要 恢复")
        require(snapshot_digest(args.from_snapshot) == args.snapshot_sha256, "快照 SHA-256 不匹配")
        print("恢复至新实例。原实例保持不变，新实例须重设账号并重新登记设备。")
    if fresh:
        require(args.action == "up", "请先运行 up 初始化")
        require(not args.runtime or args.mode == "systemd", "--runtime 仅用于 systemd")
        cfg = create(root, args)
    else:
        require((root / "instance.json").is_file(), "拒绝覆盖现有目录，请选择新的 --root")
        cfg = json.loads((root / "instance.json").read_text())
        require(not args.origin or cfg["origin"] == args.origin, "实例地址不匹配，请选择独立的 --root")
    lock = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError("此实例正在执行另一项维护操作") from None
        execute(root, cfg, args)
    finally:
        os.close(lock)


def execute(root, cfg, args):
    if args.action == "version":
        installed(root)
    if args.action in ("upgrade", "rollback"):
        replace(root, cfg, args.binary, args.binary_sha256, snapshot_digest)
    if args.action in ("up", "down", "status"):
        manage(root, cfg, args.action)
    if args.action == "backup":
        backup(root, cfg, args)
    if args.action in ("publish", "release-status", "release-cleanup"):
        directory = root / "https" / "releases"
        require((root / "https").resolve() == root / "https" and
                (root / "https").stat().st_uid == 0 and not (root / "https").stat().st_mode & 0o022 and
                "/_zephpane-release/" in (root / "https" / "nginx.conf").read_text(),
                "当前实例未配置私有更新通道")
        if args.action == "publish":
            publish(args.channel, directory, cfg["gid"])
        elif args.action == "release-cleanup":
            release_cleanup(directory, args.remove_build)
        else:
            release_status(directory)
    if args.action in ("up", "check", "link"):
        ep = Endpoint(root, cfg)
        command = f"python3 {root}/setup.py"
        if root != Path("/var/lib/zephpane"):
            command += f" --root {root}"
        if args.action == "up":
            print("检查服务启动状态。故障时运行", command, "status", flush=True)
            for retry in range(25):
                try:
                    info = ep.inspect()
                    break
                except (OSError, RuntimeError, http.client.HTTPException):
                    if retry == 24:
                        raise
                    time.sleep(0.4)
        if args.action == "check" or (args.action == "up" and (info["setup"] or (root / "bootstrap-node").exists())):
            account = args.admin or cfg["admin"]
            password = (sys.stdin.readline().rstrip("\r\n") if args.password_stdin
                        else getpass.getpass(f"请输入 {account} 的密码（12～256 位） "))
            require(12 <= len(password) <= 256, "密码长度应为 12～256 个字符")
            if args.action == "up" and not args.password_stdin:
                require(getpass.getpass("再输入一次密码 ") == password, "两次输入不一致，可重新运行 up")
            ep.check(account, password, setup=args.action == "up")
        print("导入链接", ep.link())
        print("健康检查", command, "check")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, KeyError, http.client.HTTPException,
            subprocess.SubprocessError, EOFError) as error:
        sys.exit(f"部署未完成，请核对端口、运行用户、证书或服务状态。{error}")
