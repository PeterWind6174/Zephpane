"""Start one authenticated coturn on loopback, use only generated credentials.

The check never edits a deployment, firewall or OS service. Secrets reach
coturn in a private throwaway configuration and the two peers via stdin.
"""

import argparse
import base64
import contextlib
import hashlib
import hmac
import pathlib
import os
import re
import secrets
import socket
import subprocess
import tempfile
import time


def unused_port():
    with socket.socket() as tcp, socket.socket(type=socket.SOCK_DGRAM) as udp:
        tcp.bind(("127.0.0.1", 0))
        port = tcp.getsockname()[1]
        udp.bind(("127.0.0.1", port))
        return port


@contextlib.contextmanager
def relay(server):
    server = pathlib.Path(server).resolve(strict=True)
    secret = secrets.token_hex(32)
    port = unused_port()
    with tempfile.TemporaryDirectory(prefix="zp-turn-") as tmp:
        root = pathlib.Path(tmp)
        config = root / "turn.conf"
        config.touch(mode=0o600)
        # This dedicated test accepts loopback as a peer because both WebRTC
        # peers run on this one computer. It must never listen on a LAN.
        config.write_text(
            f"""listening-ip=127.0.0.1
relay-ip=127.0.0.1
listening-port={port}
no-tls
no-tcp-relay
no-multicast-peers
allow-loopback-peers
denied-peer-ip=0.0.0.0-255.255.255.255
allowed-peer-ip=127.0.0.1
denied-peer-ip=::-ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff
min-port=48110
max-port=48190
verbose
realm=zephpane.invalid
use-auth-secret
static-auth-secret={secret}
total-quota=32
user-quota=12
no-auth-pings
relay-threads=1
no-software-attribute
log-file=stdout
simple-log
userdb={root}/turn.db
pidfile={root}/test.pid
""", encoding="ascii")
        with (root / "output").open("wb") as log:
            process = subprocess.Popen(
                [str(server), "-c", str(config)], cwd=root, stdout=log,
                stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
            )
            try:
                for _ in range(100):
                    if process.poll() is not None:
                        raise RuntimeError("coturn failed to start")
                    try:
                        with socket.create_connection(("127.0.0.1", port), 0.2):
                            break
                    except OSError:
                        time.sleep(0.05)
                else:
                    raise RuntimeError("coturn startup timed out")
                report = (root / "output").read_text(errors="replace")
                if "CONFIG ERROR" in report or "Unknown option" in report:
                    raise RuntimeError("coturn configuration rejected")
                yield port, secret
                if process.poll() is not None:
                    raise RuntimeError("coturn closed unexpectedly")
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                if os.environ.get("ZP_TRACE"):
                    report = (root / "output").read_text(errors="replace").replace(secret,"***")
                    for line in report.splitlines():
                        if re.search(r"rror|session .*:|peer usage|listener opened|WARNING|unauthorized|allocation", line, re.I):
                            print(re.sub(r"[a-zA-Z0-9+/_:-]{15,}", "…",line)[:180])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("turnserver")
    parser.add_argument("relay_test")
    parser.add_argument("--batched", action="store_true",
                        help="consume early WebRTC events at 150 ms intervals")
    args = parser.parse_args()
    peer = pathlib.Path(args.relay_test).resolve(strict=True)
    with relay(args.turnserver) as (port, secret):
        for transport in ("udp", "tcp"):
            user = f"{int(time.time()) + 180}:{secrets.token_hex(12)}"
            password = base64.b64encode(
                hmac.digest(secret.encode(), user.encode(), hashlib.sha1)
            ).decode()
            url = f"turn:127.0.0.1:{port}?transport={transport}"
            result = subprocess.run(
                [str(peer), "--turn-batched" if args.batched else "--turn"],
                capture_output=True, text=True, timeout=65,
                input=f"{url}\n{user}\n{password}\n",
            )
            routes = result.stdout.strip().splitlines()
            expected = "route=relay/{0},relay/{0} ".format(transport)
            if (result.returncode or len(routes) != 3
                    or not routes[0].startswith(expected)
                    or routes[1].split(" ")[0].count("relay") != 2
                    or not routes[2].startswith("route=host/")
                    or any("dtls_ack=ok" not in row for row in routes)):
                error = result.stderr.strip().replace(password, "[filtered]").replace(user, "[filtered]")
                raise RuntimeError(f"TURN {transport} failed {routes} {error[-1500:]}")
            print(*routes, sep="\n")
    print("coturn stopped")


if __name__ == "__main__":
    main()
