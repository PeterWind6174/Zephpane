"""One-shot, SSH-only test of real TURN/TCP on a separate Linux host.

A non-root child lives until the private control pipe closes, at most 20
minutes. No user accounts, OS services, shared configuration or public
sockets. Only the test relay address is allowed as a TURN peer. Never use a
loopback allowance on a public/deployed relay.
"""
import contextlib
import hashlib
import os
from pathlib import Path
import re
import secrets
import select
import socket
import subprocess
import sys
import tempfile
import time

HOST = "127.0.0.1"
POOL = "127.0.0.2"


def tcp_listeners(pid):
    # Only inspect sockets actually held by this child.
    owned = set()
    for fd in Path(f"/proc/{pid}/fd").iterdir():
        try:
            match = re.fullmatch(r"socket:\[(\d+)]", os.readlink(fd))
            if match:
                owned.add(match[1])
        except FileNotFoundError:
            pass
    listeners = set()
    for table in ("tcp", "tcp6"):
        for line in Path(f"/proc/{pid}/net/{table}").read_text().splitlines()[1:]:
            fields = line.split()
            if fields[9] in owned and fields[3] == "0A":
                ip, port = fields[1].split(":")
                listeners.add((ip, int(port, 16)))
    return listeners


def run_remote(binary, digest, port):
    if os.geteuid() == 0 or not 1024 < port < 65536:
        raise RuntimeError("expected an unprivileged test user and port")
    if hashlib.sha256(binary.read_bytes()).hexdigest() != digest:
        raise RuntimeError("unexpected coturn build")
    secret = sys.stdin.readline(80).strip()
    if not re.fullmatch(r"[0-9a-f]{64}", secret):
        raise RuntimeError("invalid temporary credential")
    os.umask(0o077)
    first = 43000 + secrets.randbelow(3900)
    with contextlib.ExitStack() as check:
        listener = check.enter_context(socket.socket())
        listener.bind((HOST, port))
        for relay_port in range(first, first+32):
            check.enter_context(socket.socket(type=socket.SOCK_DGRAM)).bind((POOL, relay_port))
    with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="session-") as folder:
        root = Path(folder)
        conf = root / "turn.conf"
        conf.write_text(f"""listening-ip={HOST}
relay-ip={POOL}
listening-port={port}
no-tls
no-dtls
no-udp
no-tcp-relay
no-multicast-peers
allow-loopback-peers
denied-peer-ip=0.0.0.0-255.255.255.255
allowed-peer-ip={POOL}
denied-peer-ip=::-ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff
min-port={first}
max-port={first+31}
realm=zephpane.invalid
use-auth-secret
static-auth-secret={secret}
total-quota=16
user-quota=8
no-auth-pings
relay-threads=1
no-software-attribute
log-file=stdout
simple-log
pidfile={root}/turn.pid
""", encoding="ascii")
        with (root / "turn.log").open("wb") as log:
            proc = subprocess.Popen([binary, "-c", conf], cwd=root, stdin=subprocess.DEVNULL,
                                    stdout=log, stderr=subprocess.STDOUT)
            try:
                wanted = {("0100007F", port)}
                for _ in range(80):
                    if proc.poll() is not None:
                        raise RuntimeError("private relay stopped on launch")
                    listeners = tcp_listeners(proc.pid)
                    if listeners:
                        if listeners != wanted:
                            raise RuntimeError("unexpected test listener")
                        break
                    time.sleep(.05)
                else:
                    raise RuntimeError("relay startup timeout")
                report = (root / "turn.log").read_text(errors="replace")
                if "CONFIG ERROR" in report or "Unknown option" in report:
                    raise RuntimeError("relay configuration rejected")
                print("ready", flush=True)
                deadline = time.monotonic() + 1200
                while not select.select([sys.stdin], [], [], 2)[0]:
                    if (time.monotonic() > deadline or proc.poll() is not None or
                            tcp_listeners(proc.pid) != wanted):
                        raise RuntimeError("relay stopped or violated listener bounds")
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
    print("clean", flush=True)


@contextlib.contextmanager
def linux_relay(root, digest):
    from check_relay import unused_port
    from windows_service import SSH
    if not re.fullmatch(r"/tmp/zephpane-qa-[A-Za-z0-9-]+", root):
        raise ValueError("dedicated temporary QA root required")
    if not re.fullmatch(r"[0-9a-f]{64}", digest):
        raise ValueError("expected the tested binary hash")
    port = unused_port()
    secret = secrets.token_hex(32)
    expected = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    command = (f"set -eu; cd {root}; test -O .; test ! -L work; "
               f"echo '{expected}  linux_relay.py' | sha256sum -c --status -; "
               f"cd work; exec timeout -k 10s 1230s runuser -u nobody -- env -i "
               f"PATH=/usr/bin:/bin HOME={root}/work TMPDIR={root}/work "
               f"python3 -B ../linux_relay.py {digest} {port}")
    cmd = [*SSH, "-oGatewayPorts=no", "-L", f"{HOST}:{port}:{HOST}:{port}", "relay", command]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as proc:
        ready = False
        try:
            proc.stdin.write((secret+"\n").encode("ascii"))
            if (not select.select([proc.stdout], [], [], 20)[0] or
                    proc.stdout.readline().strip() != b"ready"):
                raise RuntimeError("private Linux relay did not start")
            ready = True
            print("Linux coturn loopback verified, TURN/TCP over SSH", flush=True)
            yield port, secret
        finally:
            proc.stdin.close()
            try:
                code = proc.wait(15)
            except subprocess.TimeoutExpired:
                proc.terminate()
                proc.wait(5)
                raise
            if ready and (code or proc.stdout.read().strip() != b"clean"):
                raise RuntimeError("check private relay cleanup")


if __name__ == "__main__":
    run_remote(Path("turn-src/coturn-4.19.2/bin/turnserver").resolve(strict=True),
               sys.argv[1], int(sys.argv[2]))
