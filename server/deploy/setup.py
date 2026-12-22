#!/usr/bin/env python3
"""One Linux instance. Configuration, state, TLS keys and logs never enter an image."""
import argparse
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
        location / {{
            proxy_pass http://127.0.0.1:{control};
            proxy_http_version 1.1;
            proxy_buffering off;
            proxy_request_buffering off;
            proxy_cache off;
            proxy_set_header Host $http_host;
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
    for name in ("setup.py", "diagnose.py"):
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
    for name in ("https", "turn"):
        os.chown(root / name, *owner)
        (root / name).chmod(0o500)
    if args.mode == "systemd":
        units(root, cfg, args)
    else:
        write(root / "compose.json", json.dumps(compose(root, cfg, args), indent=2))
    os.chown(root / "store", *owner)
    root.chmod(0o711)
    run(root / binary.name, "init", user=uid, group=gid, extra_groups=[], cwd=root,
        stdout=subprocess.DEVNULL, env={"ZP_STATE": str(state), "ZP_LISTEN": f"127.0.0.1:{args.control}"})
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
    p.add_argument("action", choices=["up", "down", "check", "link", "status"])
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
    if fresh:
        require(args.action == "up", "请先运行 up 初始化")
        require(not args.runtime or args.mode == "systemd", "--runtime 仅用于 systemd")
        cfg = create(root, args)
    else:
        require((root / "instance.json").is_file(), "拒绝覆盖现有目录，请选择新的 --root")
        cfg = json.loads((root / "instance.json").read_text())
        require(not args.origin or cfg["origin"] == args.origin, "实例地址不匹配，请选择独立的 --root")
    if args.action in ("up", "down", "status"):
        manage(root, cfg, args.action)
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
