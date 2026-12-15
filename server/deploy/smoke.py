#!/usr/bin/env python3
"""Exercise one disposable loopback instance using only the Python standard library."""
import argparse
import contextlib
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import secrets
import select
import subprocess
import tempfile


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def cli(binary, directory, *args):
    result = subprocess.run(
        [binary, *args],
        env={**os.environ, "ZP_STATE": str(directory), "ZP_LISTEN": "127.0.0.1:0"},
        capture_output=True, check=True, timeout=20, text=True,
    )
    return result.stdout.strip()


@contextlib.contextmanager
def instance(binary, directory, *, with_process=False, port=0):
    if type(port) is not int or (port != 0 and not 1024 <= port <= 65535):
        raise ValueError("Expected a loopback test port")
    proc = subprocess.Popen(
        [binary, "serve"],
        env={**os.environ, "ZP_STATE": str(directory), "ZP_LISTEN": f"127.0.0.1:{port}"},
        stdout=subprocess.PIPE, stdin=subprocess.DEVNULL, text=True,
    )
    try:
        require(select.select([proc.stdout], [], [], 15)[0], "listener timeout")
        match = re.fullmatch(r"Listening on 127\.0\.0\.1:(\d+)", proc.stdout.readline().strip())
        require(match, "unexpected listener")
        port = int(match[1])

        def req(path, body=None, token=None, expected=200):
            connection = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
            try:
                headers = {"Content-Type": "application/json"}
                if token:
                    headers["Authorization"] = "Bearer " + token
                connection.request("POST" if body is not None else "GET", path,
                                   json.dumps(body) if body is not None else None, headers)
                response = connection.getresponse()
                require(response.status == expected, f"{path} returned {response.status}")
                return json.loads(response.read())
            finally:
                connection.close()

        require(req("/healthz")["ok"], "unhealthy")
        print(f"Loopback {port} healthy")
        yield (req, proc) if with_process else req
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise
        proc.stdout.close()
        require(proc.returncode == 0, "unclean shutdown")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--workdir", type=Path, default=None)
    opts = parser.parse_args()
    binary = opts.binary.resolve(strict=True)
    print("SHA-256", hashlib.sha256(binary.read_bytes()).hexdigest())
    with tempfile.TemporaryDirectory(prefix="zephpane-smoke-", dir=opts.workdir) as folder:
        root = Path(folder)
        directory, restored = root / "fresh", root / "restored"
        cli(binary, directory, "init")
        cli(binary, directory, "check")
        with instance(binary, directory) as req:
            before = req("/v1/info")
            require(before["setup"], "setup not offered")
            login = {"login": "synthetic", "password": secrets.token_urlsafe(32)}
            setup = {**login, "code": (directory / "setup.key").read_text().strip()}
            account = req("/v1/setup", setup)
            require(account["admin"], "administrator missing")
            req("/v1/setup", setup, expected=401)
            invite = req("/v1/admin", {"op": "invite"}, account["token"])
            register = {"login": "synthetic_peer", "password": secrets.token_urlsafe(32), "code": invite["code"]}
            peer = req("/v1/register", register)
            req("/v1/register", register, expected=401)
            req("/v1/admin", {"op": "overview"}, peer["token"], 403)
            req("/v1/admin", {"op": "disable", "user": peer["user"]}, account["token"])
            req("/v1/login", register, expected=401)
            backup = req("/v1/admin", {"op": "backup"}, account["token"])
            require((directory / backup["file"]).is_file(), "snapshot missing")
            req("/v1/logout", {}, account["token"])
            req("/v1/admin", {"op": "overview"}, account["token"], 401)
        cli(binary, restored, "restore", directory / backup["file"])
        with instance(binary, restored) as req:
            info = req("/v1/info")
            require(info["setup"] and info["instance"] != before["instance"], "restore failed to rotate trust")
            req("/v1/login", login, expected=401)
            req("/v1/setup", {"login": "recovered", "password": secrets.token_urlsafe(32),
                              "code": (restored / "setup.key").read_text().strip()})
    require(not root.exists(), "test directory remains")
    print("PASS setup, registration, replay, access control, backup, restore, shutdown, cleanup")


if __name__ == "__main__":
    main()
