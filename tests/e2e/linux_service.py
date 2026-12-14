"""One-shot Linux control plane reached only through private SSH forwards.

The executable and both Python fixtures must be staged in a dedicated,
root-owned QA directory. Only the empty work directory is writable by the
unprivileged process. Test credentials travel on the private pipe, never as
arguments. No OS service or public listening address is created.
"""
import contextlib
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import select
import subprocess
import sys
import tempfile
import time

from linux_relay import HOST, tcp_listeners


def run_remote(binary, digest, port):
    if os.geteuid() == 0 or not 1024 < port < 65536:
        raise RuntimeError("expected an unprivileged test user and port")
    if hashlib.sha256(binary.read_bytes()).hexdigest() != digest:
        raise RuntimeError("unexpected service build")
    os.umask(0o077)
    if not select.select([sys.stdin], [], [], 20)[0]:
        raise RuntimeError("no configuration")
    cfg = json.loads(sys.stdin.readline(4096))
    if not isinstance(cfg, dict) or set(cfg) != {"nodes"}:
        raise RuntimeError("expected only isolated test nodes")
    with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="service-") as folder:
        state = Path(folder) / "instance"
        env = {**os.environ, "ZP_STATE": str(state), "ZP_LISTEN": f"{HOST}:{port}"}
        for operation in ("init", "check"):
            subprocess.run([binary, operation], env=env, stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL, check=True, timeout=12)
            if operation == "init":
                (state / "config.json").write_text(json.dumps(cfg), encoding="ascii")
        proc = subprocess.Popen([binary, "serve"], env=env, stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, bufsize=0)
        try:
            wanted = {("0100007F", port)}
            if (not select.select([proc.stdout], [], [], 12)[0] or
                    proc.stdout.readline().decode().strip() != f"Listening on {HOST}:{port}" or
                    tcp_listeners(proc.pid) != wanted):
                raise RuntimeError("unexpected service listener")
            code = (state / "setup.key").read_text().strip()
            print(json.dumps({"ready": True, "setup": code}), flush=True)
            deadline = time.monotonic() + 1200
            while not select.select([sys.stdin], [], [], 2)[0]:
                if (time.monotonic() > deadline or proc.poll() is not None or
                        tcp_listeners(proc.pid) != wanted):
                    raise RuntimeError("service stopped or violated listener bounds")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(8)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
            proc.stdout.close()
            if proc.returncode != 0:
                raise RuntimeError("unclean service shutdown")
    print("clean", flush=True)


def client(port):
    def request(path, body=None, token=None, expected=200):
        if not path.startswith(("/v1/", "/healthz")):
            raise ValueError("unexpected test path")
        headers = {"Content-Type": "application/json"}
        if token:
            headers["Authorization"] = "Bearer " + token
        connection = http.client.HTTPConnection(HOST, port, timeout=10)
        try:
            connection.request("POST" if body is not None else "GET", path,
                               json.dumps(body) if body is not None else None, headers)
            response = connection.getresponse()
            if response.status != expected:
                raise RuntimeError(f"{path} returned {response.status}")
            return json.loads(response.read())
        finally:
            connection.close()
    return request


@contextlib.contextmanager
def linux_service(root, digest, nodes):
    from check_relay import unused_port
    from windows_service import SSH
    if not re.fullmatch(r"/tmp/zephpane-qa-[A-Za-z0-9-]+", root):
        raise ValueError("dedicated temporary QA root required")
    if not re.fullmatch(r"[0-9a-f]{64}", digest):
        raise ValueError("expected the tested binary hash")
    port = unused_port()
    checks = ""
    for name in ("linux_service.py", "linux_relay.py"):
        expected = hashlib.sha256(Path(__file__).with_name(name).read_bytes()).hexdigest()
        checks += f"test -O {name}; test ! -L {name}; echo '{expected}  {name}' | sha256sum -c --status -; "
    command = (f"set -eu; cd {root}; test -O .; test ! -L work; "
               f"test -O zephpane-server; test ! -L zephpane-server; {checks}"
               f"cd work; exec timeout -k 10s 1230s runuser -u nobody -- env -i "
               f"PATH=/usr/bin:/bin HOME={root}/work TMPDIR={root}/work "
               f"python3 -B ../linux_service.py {digest} {port}")
    cmd = [*SSH, "-oGatewayPorts=no", "-L", f"{HOST}:{port}:{HOST}:{port}", "relay", command]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as proc:
        ready = False
        try:
            proc.stdin.write((json.dumps({"nodes": nodes}) + "\n").encode("ascii"))
            if not select.select([proc.stdout], [], [], 25)[0]:
                raise RuntimeError("Linux service unreachable")
            start = json.loads(proc.stdout.readline())
            ready = start.get("ready") is True
            request = client(port)
            if not ready or not request("/healthz")["ok"]:
                raise RuntimeError("Linux service failed its health check")
            if request("/v1/info")["origin"] != f"http://{HOST}:{port}":
                raise RuntimeError("Linux service origin mismatch")
            print("Linux service loopback verified, control over SSH", flush=True)
            yield request, start["setup"]
        finally:
            proc.stdin.close()
            try:
                code = proc.wait(18)
            except subprocess.TimeoutExpired:
                proc.terminate()
                proc.wait(5)
                raise
            if ready and (code or proc.stdout.read().strip() != b"clean"):
                raise RuntimeError("check private service cleanup")


if __name__ == "__main__":
    run_remote(Path(__file__).resolve().with_name("zephpane-server"), sys.argv[1], int(sys.argv[2]))
