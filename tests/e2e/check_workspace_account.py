"""Exercise the offscreen Windows workspace with disposable accounts.

The host worker is a ticket observer. It cannot access a desktop, authorize
input or set up media. check_service.py separately tests the actual transport.
"""
import argparse
import contextlib
import json
from pathlib import Path
import re
import secrets
import select
import subprocess
import tempfile
import time

from check_service import Desk, cli, instance, require
from check_service_idle import suspended
from windows_service import SSH, loopback_forward


@contextlib.contextmanager
def workspace(exe, qt_bin, config):
    if not re.fullmatch(r"(?:[A-Za-z0-9_-]+/)+win_workspace_test\.exe", exe):
        raise ValueError("expected a home-relative Windows workspace test")
    if not re.fullmatch(r"(?:[A-Za-z0-9_][A-Za-z0-9_.-]*/)+bin", qt_bin):
        raise ValueError("expected a home-relative Qt bin directory")
    command = (
        "$ErrorActionPreference='Stop';$env:ZP_ACCOUNT_FIXTURE='1';"
        "$env:QTEST_FUNCTION_TIMEOUT='360000';"
        "$env:QT_QPA_PLATFORM='offscreen';$env:QT_QUICK_BACKEND='software';"
        "$env:QML_DISABLE_DISK_CACHE='1';$env:QT_QPA_FONTDIR=Join-Path $env:SystemRoot 'Fonts';"
        f"$env:PATH=(Resolve-Path -LiteralPath './{qt_bin}').Path+';'+$env:PATH;"
        f"& './{exe}' isolatedServer -o -,txt;exit $LASTEXITCODE")
    with loopback_forward(exe, config["origin"]), subprocess.Popen(
            [*SSH, "win", command], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            bufsize=0) as host:
        try:
            host.stdin.write(json.dumps(config).encode() + b"\n")
            yield host
        finally:
            host.stdin.close()
            try:
                host.wait(6)
            except subprocess.TimeoutExpired:
                host.terminate()
                host.wait(6)


def read_status(host, ready, timeout=50, marker=None):
    # Only accept test protocol lines. Never echo a password, key or code.
    limit = time.monotonic() + timeout
    passed = False
    failed = False
    line = None
    while (time.monotonic() < limit and
           select.select([host.stdout], [], [], max(0, limit - time.monotonic()))[0]):
        raw = host.stdout.readline()
        if not raw:
            break
        row = raw.strip()
        if marker and row == marker and not failed:
            return
        # No identifiers or account data are included in the expiry timeline.
        if re.fullmatch(rb"fixture-state \d+ (form|signing|online|offline) "
                        rb"(ok|failed|login|denied|clock|network|pin) [01] [01]", row):
            print(row.decode("ascii"), flush=True)
        if row.startswith(b"fixture-ready "):
            match = re.fullmatch(rb"fixture-ready ([A-Za-z0-9_-]{24}) (-|[A-Za-z0-9_-]{16})", row)
            require(ready and match and not failed, "malformed workspace response")
            return tuple(part.decode("ascii") for part in match.groups())
        if row.startswith(b"FAIL!"):
            failed = True
        if match := re.search(rb"win_workspace_test\.cpp\((\d+)\)", row):
            line = int(match[1])
        if row.startswith(b"PASS") and b"::isolatedServer()" in row:
            passed = True
        if row.startswith(b"********* Finished testing"):
            break
    require(not marker and not ready and not failed and passed and host.wait(8) == 0,
            f"offscreen workspace did not complete (line {line}, exit {host.poll()})")


def run(server, viewer, host, qt_bin, scenario):
    with tempfile.TemporaryDirectory(prefix="zp-workspace-") as temp:
        directory = Path(temp) / "instance"
        cli(server, directory, "init")
        with instance(server, directory, with_process=True) as (request, child):
            info = request("/v1/info")
            base = {"origin": info["origin"], "pin": info["public_key"]}
            login = {"login": "alpha", "password": secrets.token_urlsafe(32)}
            admin = request("/v1/setup", {
                **login, "code": (directory / "setup.key").read_text().strip()})
            helper = login
            temporary = scenario in ("assist", "assist-deny")
            if temporary:
                helper = {"login": "beta", "password": secrets.token_urlsafe(32)}
                invite = request("/v1/admin", {"op": "invite"}, admin["token"])
                request("/v1/register", {**helper, "code": invite["code"]})
            with workspace(host, qt_bin, {**base, **login, "scenario": scenario}) as win:
                if scenario == "expire":
                    read_status(win, False, timeout=370)
                elif scenario == "interrupt":
                    read_status(win, False, marker=b"fixture-suspend")
                    with suspended(child):
                        read_status(win, False, timeout=18, marker=b"fixture-offline")
                    read_status(win, False)
                else:
                    args = {**base, **helper, "rights": 31, "mode": "direct", "node": ""}
                    connect(win, viewer, args, scenario, temporary)
        cli(server, directory, "check")
    print(f"Windows workspace {scenario}: verified", flush=True)


def connect(win, viewer, args, scenario, temporary):
    identity, code = read_status(win, True)
    require((code != "-") == temporary, "unexpected assistance code")
    with Desk(viewer, "viewer", args) as mac:
        state = "online" if temporary else "pending"
        mac.wait(lambda: mac.state.get("state") == state)
        win.stdin.write(mac.state["key"].encode("ascii") + b"\n")
        mac.wait(lambda: mac.state.get("state") == "online")
        require(not mac.has("grant"), "premature grant")
        cmd = {"op": "connect", "host": identity}
        if temporary:
            cmd["code"] = code
        mac.pump(cmd)
        read_status(win, False)
        if scenario in ("deny", "assist-deny"):
            mac.wait(lambda: mac.has("error") or mac.has("grant"), allow_error=True)
            require(not mac.has("grant") and mac.event("error") == "error ended",
                    "unexpected rejection result")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", help="SSH-home-relative path to win_workspace_test.exe")
    parser.add_argument("qt_bin", help="SSH-home-relative path to Qt/bin")
    parser.add_argument("--scenario", choices=["accept", "deny", "assist", "assist-deny", "expire", "interrupt"],
                        action="append", help="repeatable, timeouts and interruption are opt-in")
    args = parser.parse_args()
    for scenario in args.scenario or ["deny", "accept", "assist", "assist-deny"]:
        run(args.server.resolve(strict=True), args.viewer.resolve(strict=True),
            args.host, args.qt_bin, scenario)


if __name__ == "__main__":
    main()
