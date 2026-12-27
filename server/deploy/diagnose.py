"""Operator checks for a local Zephpane installation. Never log credentials."""
import base64
from contextlib import contextmanager
import hashlib
import hmac
import http.client
import json
import secrets
import socket
import ssl
import struct
import time
from urllib.parse import quote, urlsplit


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def b64(value):
    return base64.b64encode(value).decode("ascii")


def check_turn(bind, port, secret):
    # RFC 8489 long-term authentication and RFC 8656 Allocate / Refresh.
    # Use a short-lived TURN REST identity, exactly as the server does.
    def attr(kind, data):
        return struct.pack("!HH", kind, len(data)) + data + b"\0" * (-len(data) % 4)

    def message(kind, body, key=None):
        tid = secrets.token_bytes(12)
        header = struct.pack("!HHI12s", kind, len(body) + (24 if key else 0), 0x2112A442, tid)
        packet = header + body
        if key:
            packet += attr(8, hmac.digest(key, packet, "sha1"))
        udp.send(packet)
        data = udp.recv(4096)
        reply, size, magic, reply_id = struct.unpack_from("!HHI12s", data)
        require(reply_id == tid and magic == 0x2112A442 and size + 20 == len(data), "TURN 响应无效")
        items, cursor = {}, 20
        while cursor < len(data):
            tag, length = struct.unpack_from("!HH", data, cursor)
            end = cursor + 4 + length
            require(end <= len(data), "TURN 响应截断")
            items[tag] = data[cursor + 4:end]
            if tag == 8 and key:
                signed = data[:2] + struct.pack("!H", end - 20) + data[4:cursor]
                require(hmac.compare_digest(items[tag], hmac.digest(key, signed, "sha1")),
                        "TURN 响应认证失败")
                break
            cursor = end + (-length % 4)
        require(not key or 8 in items, "TURN 响应未经认证")
        return reply, items

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.settimeout(3)
        udp.connect((bind, port))
        transport = attr(0x19, b"\x11\0\0\0")
        kind, challenge = message(3, transport)
        require(kind == 0x113 and challenge.get(9, b"")[2:4] == b"\x04\x01"
                and 20 in challenge and 21 in challenge, "TURN 未返回 401 认证挑战")
        username = (str(int(time.time()) + 60) + ":" + secrets.token_hex(12)).encode()
        password = base64.b64encode(hmac.digest(secret.encode(), username, "sha1"))
        auth = attr(6, username) + attr(20, challenge[20]) + attr(21, challenge[21])
        key = hashlib.md5(b":".join([username, challenge[20], password])).digest()
        begin = time.monotonic()
        kind, reply = message(3, transport + attr(13, struct.pack("!I", 60)) + auth, key)
        require(kind == 0x103 and 22 in reply and 13 in reply, "TURN 分配失败")
        delay = (time.monotonic() - begin) * 1000
        kind, reply = message(4, attr(13, bytes(4)) + auth, key)
        require(kind == 0x104 and reply.get(13) == bytes(4), "TURN 释放失败")
        print(f"✓ TURN UDP 已分配并释放（本机 {delay:.1f} ms）")


class Endpoint:
    def __init__(self, root, config):
        self.root, self.cfg = root, config
        self.origin = config["origin"]
        self.url = urlsplit(self.origin)
        ca = root / "ca.pem"
        self.context = ssl.create_default_context(cafile=str(ca) if ca.exists() else None)

    def request(self, path, body=None, ws=False, token=None, timeout=4):
        # Connect locally even behind NAT, still verifying the advertised name,
        # certificate chain and the service public key. Do not follow redirects.
        c = http.client.HTTPSConnection(self.url.hostname, self.url.port or 443,
                                        timeout=timeout, context=self.context)
        headers = {"Host": self.url.netloc, "Content-Type": "application/json"}
        if token:
            headers["Authorization"] = "Bearer " + token
        if ws:
            key = b64(secrets.token_bytes(16))
            headers.update({"Upgrade": "websocket", "Connection": "Upgrade",
                            "Sec-WebSocket-Version": "13", "Sec-WebSocket-Key": key})
        try:
            raw = socket.create_connection((self.cfg["bind"], c.port), timeout=timeout)
            c.sock = self.context.wrap_socket(raw, server_hostname=self.url.hostname)
            c.request("POST" if body is not None else "GET", path,
                      json.dumps(body).encode() if body is not None else None, headers)
            with c.getresponse() as r:
                if ws:
                    accept = b64(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
                    require(r.status == 101 and r.getheader("Sec-WebSocket-Accept") == accept,
                            "WebSocket 失败，请检查 HTTPS 反代的 Upgrade 配置")
                    return
                require(r.status == 200, f"{path} 返回 HTTP {r.status}，请检查服务与登录信息")
                return json.loads(r.read(65536))
        finally:
            c.close()

    def inspect(self):
        info = self.request("/v1/info")
        require(info["origin"] == self.origin, "服务地址不一致")
        pinfile = self.root / "public_key"
        if pinfile.exists():
            require(info["public_key"] == pinfile.read_text().strip(), "实例公钥已变化，请核实恢复记录")
        else:
            local = http.client.HTTPConnection("127.0.0.1", self.cfg["control"], timeout=3)
            try:
                local.request("GET", "/v1/info", headers={"Host": self.url.netloc})
                with local.getresponse() as r:
                    require(r.status == 200 and json.loads(r.read(65536))["public_key"] == info["public_key"],
                            "反向代理与本机服务公钥不一致")
            finally:
                local.close()
            with pinfile.open("x") as f:
                f.write(info["public_key"])
        return info

    def link(self):
        pin = (self.root / "public_key").read_text().strip()
        return "zephpane://server?v=1&origin=" + quote(self.origin, safe="") + "&pin=" + pin + "&mode=auto&node=home"

    @contextmanager
    def login(self, account, password, setup=False):
        body = {"login": account, "password": password}
        if setup:
            secret = self.root / "store" / "instance" / "setup.key"
            session = self.request("/v1/setup", {**body, "code": secret.read_text().strip()})
        else:
            session = self.request("/v1/login", body)
        token = session.get("token")
        require(token, "登录失败")
        try:
            yield token
        finally:
            self.request("/v1/logout", {}, token=token)

    def check(self, account, password, setup=False):
        info = self.inspect()
        print("✓ HTTPS 证书与实例公钥")
        require(not info["setup"] or setup, "尚未初始化管理员，请再运行 up")
        with self.login(account, password, setup=info["setup"]) as token:
            self.check_node(account, setup, token)

    def check_node(self, account, setup, token):
        print("✓ 账号登录")
        self.request("/v1/ws", ws=True)
        print("✓ WebSocket 升级")
        state = self.root / "store" / "instance" / "config.json"
        check_turn(self.cfg["bind"], self.cfg["turn"], json.loads(state.read_text())["nodes"][0]["secret"])
        pending = self.root / "bootstrap-node"
        if setup and pending.exists():
            limits = {"enabled": True, "sessions": 8, "kbps": 0, "quota": 0}
            self.request("/v1/admin", {"op": "node", "id": "home", "limits": limits}, token=token)
            pending.unlink()
        if account.lower() == self.cfg["admin"].lower():
            overview = self.request("/v1/admin", {"op": "overview"}, token=token)
            node = next((node for node in overview["nodes"] if node["id"] == "home"), None)
            require(node and node["limits"]["enabled"], "账号服务未开放 home 节点，请在管理页检查")
            print("✓ 中继节点 home 已启用" + ("" if node["available"] else "，当前没有空位"))
