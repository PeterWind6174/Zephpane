"""Exercise saved login across a local service restart in isolated clients.

Only an ephemeral loopback service and random setup credentials are used.
The Windows fixture uses DPAPI in QTemporaryDir. The Mac fixture uses the
production state machine with in-memory keys, never a personal Keychain.
"""
import argparse
import contextlib
import json
import os
from pathlib import Path
import secrets
import sqlite3
import subprocess
import tempfile
import time
from urllib.parse import urlsplit

from check_workspace_account import cli, expect, instance, require, workspace


@contextlib.contextmanager
def mac(binary, config):
    env = dict(os.environ, ZP_ACCOUNT_FIXTURE="1", QTEST_FUNCTION_TIMEOUT="120000",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software")
    with subprocess.Popen([str(binary), "savedSignIn", "-o", "-,txt"], env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as child:
        try:
            child.stdin.write(json.dumps(config).encode() + b"\n")
            yield child
        finally:
            child.stdin.close()
            try:
                child.wait(timeout=4)
            except subprocess.TimeoutExpired:
                child.terminate()
                child.wait(timeout=5)


def saved(binary, host, qt_bin, viewer, resume):
    role = "Mac" if viewer else "Windows"
    with tempfile.TemporaryDirectory(prefix="zp-login-") as root, contextlib.ExitStack() as stack:
        directory = Path(root) / "instance"
        cli(binary, directory, "init")
        with instance(binary, directory) as req:
            info = req("/v1/info")
            port = urlsplit(info["origin"]).port
            account = {"login": "disposable", "password": secrets.token_urlsafe(32)}
            admin = req("/v1/setup", {**account, "code": (directory / "setup.key").read_text().strip()})
            req("/v1/logout", {}, admin["token"])
            args = dict(account, origin=info["origin"], pin=info["public_key"], scenario="saved-login")
            fixture = mac(viewer, args) if viewer else workspace(host, qt_bin, args)
            client = stack.enter_context(fixture)
            expect(client, role, rb"fixture-saved")
            if info.get("persistent_device") and info.get("personal_devices"):
                with contextlib.closing(sqlite3.connect(
                        f"file:{directory / 'state.sqlite'}?mode=ro", uri=True)) as db:
                    until, = db.execute("SELECT expires FROM remembered_devices").fetchone()
                    require(until == 253402300799, "personal receipt still expires after 30 days")
        expect(client, role, rb"fixture-offline", timeout=30)
        with instance(resume or binary, directory, port=port) as req:
            current = req("/v1/info")
            require(info["boot"] != current["boot"] and info["instance"] == current["instance"],
                    "instance or boot mismatch")
            expect(client, role, rb"fixture-recovered")
            expect(client, role, rb"fixture-signed-out")
            with contextlib.closing(sqlite3.connect(
                    f"file:{directory / 'state.sqlite'}?mode=ro", uri=True)) as db:
                deadline = time.monotonic() + 5
                while db.execute("SELECT count(*) FROM remembered_devices").fetchone()[0]:
                    require(time.monotonic() < deadline, "receipt survived explicit logout")
                    time.sleep(.05)
                require(db.execute("SELECT count(*) FROM devices").fetchone()[0] == 1,
                        "device identity changed")
            client.stdin.write(b"done\n")
            expect(client, role, rb"PASS.*::savedSignIn\(\)")
            require(client.wait(timeout=10) == 0, "fixture error")
        print(f"{role} verified sign in, resume, service loss, recovery and logout", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("--resume-server", type=Path, help="test a compatible server upgrade during recovery")
    parser.add_argument("--viewer", type=Path)
    parser.add_argument("--host")
    parser.add_argument("--qt-bin")
    args = parser.parse_args()
    if not (args.viewer or args.host) or bool(args.host) != bool(args.qt_bin):
        parser.error("specify --viewer, or --host with --qt-bin, or both")
    server = args.server.resolve(strict=True)
    resume = args.resume_server.resolve(strict=True) if args.resume_server else None
    if args.viewer:
        saved(server, None, None, args.viewer.resolve(strict=True), resume)
    if args.host:
        saved(server, args.host, args.qt_bin, None, resume)


if __name__ == "__main__":
    main()
