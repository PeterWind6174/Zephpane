"""Exercise the offscreen Windows workspace with disposable accounts.

The default worker observes tickets. In the reconnect test both offscreen
workspaces use a real authenticated control channel with a synthetic host.
No host worker here can capture a desktop or accept input. check_service.py
separately tests the video channel and candidate selection.
"""
import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import secrets
import select
import subprocess
import tempfile
import time
from urllib.parse import urlencode

from check_service import Desk, cli, instance, require
from check_service_idle import suspended
from windows_service import SSH, loopback_forward


@contextlib.contextmanager
def workspace(exe, qt_bin, config):
    if not re.fullmatch(r"(?:[A-Za-z0-9_-]+/)+win_workspace_test\.exe", exe):
        raise ValueError("expected a home-relative Windows workspace test")
    if not re.fullmatch(r"(?:[A-Za-z0-9_][A-Za-z0-9_.-]*/)+bin", qt_bin):
        raise ValueError("expected a home-relative Qt bin directory")
    case = "savedSignIn" if config["scenario"] == "saved-login" else "isolatedServer"
    command = (
        "$ErrorActionPreference='Stop';$env:ZP_ACCOUNT_FIXTURE='1';"
        "$env:QTEST_FUNCTION_TIMEOUT='360000';"
        "$env:QT_QPA_PLATFORM='offscreen';$env:QT_QUICK_BACKEND='software';"
        "$env:QML_DISABLE_DISK_CACHE='1';$env:QT_QPA_FONTDIR=Join-Path $env:SystemRoot 'Fonts';"
        f"$env:PATH=(Resolve-Path -LiteralPath './{qt_bin}').Path+';'+$env:PATH;"
        f"& './{exe}' {case} -o -,txt;exit $LASTEXITCODE")
    if config["origin"].startswith("https://"):
        # Only the test executable's adjacent, pre-provisioned public fixture CA.
        command = (f"$env:ZP_CA_FILE=(Resolve-Path -LiteralPath './{exe}.ca.pem').Path;"
                   f"$env:ZP_CA_ORIGIN='{config['origin']}';" + command)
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


@contextlib.contextmanager
def controller(server, linux):
    if linux:
        from linux_service import linux_service
        with linux_service(*linux, []) as (request, setup):
            yield request, setup, None
        return
    with tempfile.TemporaryDirectory(prefix="zp-workspace-") as temp:
        directory = Path(temp) / "instance"
        cli(server, directory, "init")
        with instance(server, directory, with_process=True) as (request, child):
            yield request, (directory / "setup.key").read_text().strip(), child
        cli(server, directory, "check")


def run(server, viewer, host, qt_bin, scenario, linux=None):
    with controller(server, linux) as (request, setup, child):
        info = request("/v1/info")
        base = {"origin": info["origin"], "pin": info["public_key"]}
        if scenario == "personal":
            base["link"] = "zephpane://server?" + urlencode(
                {"v": 1, **base, "mode": "auto", "node": ""})
        automatic = info.get("personal_devices") is True
        login = {"login": "alpha", "password": secrets.token_urlsafe(32)}
        admin = request("/v1/setup", {
            **login, "code": setup})
        helper = login
        temporary = scenario in ("assist", "assist-deny", "assist-watch")
        if temporary:
            helper = {"login": "beta", "password": secrets.token_urlsafe(32)}
            invite = request("/v1/admin", {"op": "invite"}, admin["token"])
            request("/v1/register", {**helper, "code": invite["code"]})
        with workspace(host, qt_bin, {**base, **login, "scenario": scenario,
                                      "autoEnroll": automatic}) as win:
            if scenario in ("reconnect", "view-control", "pair-again", "personal"):
                require(scenario not in ("personal", "pair-again") or automatic,
                        "personal enrollment unsupported")
                reconnect(win, viewer, {**base, **login, "viewOnly": scenario in ("view-control", "pair-again"),
                                        "pairAgain": scenario == "pair-again",
                                        "personal": scenario == "personal"})
            elif scenario == "expire":
                read_status(win, False, timeout=370)
            elif scenario == "interrupt":
                read_status(win, False, marker=b"fixture-suspend")
                with suspended(child):
                    read_status(win, False, timeout=18, marker=b"fixture-offline")
                read_status(win, False)
            else:
                args = {**base, **helper, "rights": 31, "mode": "direct", "node": ""}
                connect(win, viewer, args, scenario, temporary, automatic)
    print(f"Windows workspace {scenario}: verified", flush=True)


def connect(win, viewer, args, scenario, temporary, automatic):
    identity, code = read_status(win, True)
    require((code != "-") == temporary, "unexpected assistance code")
    with Desk(viewer, "viewer", args) as mac:
        state = "online" if temporary or automatic else "pending"
        mac.wait(lambda: mac.state.get("state") == state)
        win.stdin.write(mac.state["key"].encode("ascii") + b"\n")
        mac.wait(lambda: mac.state.get("state") == "online")
        require(not mac.has("grant"), "premature grant")
        cmd = {"op": "connect", "host": identity}
        if temporary:
            cmd["code"] = code
            if scenario == "assist-watch":
                cmd["limit"] = 3  # Desktop and Fusion, no Input, Launch or data.
        mac.pump(cmd)
        if scenario == "assist-watch":
            read_status(win, False, marker=b"fixture-watch-ready")
            mac.wait(lambda: mac.has("grant"))
            require(mac.event("grant") == "grant 3 1" and not mac.has("binding"),
                    "assistance must be temporary and view-only")
            win.stdin.write(b"watch-checked\n")
        read_status(win, False)
        if scenario in ("deny", "assist-deny"):
            mac.wait(lambda: mac.has("error") or mac.has("grant"), allow_error=True)
            require(not mac.has("grant") and mac.event("error") == "error ended",
                    "unexpected rejection result")


def expect(proc, role, pattern, timeout=35):
    """Consume only our test protocol. Do not echo login or key material."""
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        if not select.select([proc.stdout], [], [], max(0, until - time.monotonic()))[0]:
            break
        line = proc.stdout.readline().strip()
        if not line and proc.poll() is not None:
            break
        if line.startswith(b"FAIL!") or b"QFATAL " in line:
            # Include only a whitelisted source location, never the compared
            # values (which can be credentials or network identities).
            location = "unknown"
            for _ in range(8):
                if not select.select([proc.stdout], [], [], 0.8)[0]:
                    break
                detail = proc.stdout.readline()
                source = re.search(rb"(win_workspace_test\.cpp|ViewerTests\.cpp|AccountViewerFixture\.h)"
                                   rb"[:(](\d{1,6})\b", detail)
                if source:
                    location = b":".join(source.groups()).decode("ascii")
                    break
                if not detail or detail.startswith(b"Totals:"):
                    break
            raise RuntimeError(f"{role} fixture failed at {location} during {pattern}")
        if line.startswith(b"fixture-"):
            hit = re.fullmatch(pattern, line)
            require(hit, f"{role} unexpected transition during {pattern}")
            return hit
        if line.startswith(b"PASS") and re.fullmatch(pattern, line):
            return True
    raise RuntimeError(f"{role} timed out during {pattern}")


def reconnect(win, viewer, config):
    host, code = read_status(win, True)
    app = viewer.with_name("viewer_test")
    require(code == "-" and app.is_file(), "expected offscreen account fixtures")
    lan_key, beacon = expect(win, "Windows", rb"fixture-card ([A-Fa-f0-9]{64}) ([a-f0-9]{164})").groups()
    config = {**config, "lanPublic": lan_key.decode("ascii"), "beacon": beacon.decode("ascii")}
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
               ZP_ACCOUNT_FIXTURE="1", QML_DISABLE_DISK_CACHE="1", QTEST_FUNCTION_TIMEOUT="300000")
    with subprocess.Popen([app, "accountSessions", "-o", "-,txt"], env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as mac:
        try:
            mac.stdin.write(json.dumps({**config, "host": host}).encode() + b"\n")
            key = expect(mac, "Mac", rb"fixture-key ([A-Za-z0-9_-]{43})").group(1)
            win.stdin.write(key + b"\n")
            if config["viewOnly"]:
                expect(mac, "Mac", rb"fixture-refused signed-in no-grant")
                print("workspace refusal=signed-in no-grant", flush=True)
            seen = set()
            grants = [3, 3, 15, 3, 3] if config["viewOnly"] else [15, 3, 15, 447, 434, 65551, 15, 15]
            if config["personal"]:
                grants = [130575, 3, 130815, 114399, 130575]
            for number, rights in enumerate(grants, start=1):
                if number > 1:
                    mac.stdin.write(b"ready\n")
                if number == 2 and not config["personal"]:
                    expect(mac, "Mac", rb"fixture-dual signed separate-grants stable-route")
                    print("workspace signed dual path, separate grants and manual selection=ok", flush=True)
                pattern = rb"fixture-proof ([0-9a-f]{64})"
                proof = expect(mac, "Mac", pattern).group(1)
                require(proof not in seen and proof == expect(win, "Windows", pattern).group(1),
                        "codes mismatched or repeated")
                seen.add(proof)
                quick = config["personal"] or number not in ((1, 3) if config["viewOnly"] else (1, 4, 6))
                if not quick:
                    mac.stdin.write(b"match\n")
                if not config["personal"] and not config["viewOnly"] and number == 5:
                    expect(mac, "Mac", rb"fixture-agent scoped-once")
                    print("workspace MCP independent scoped handoff=ok", flush=True)
                if number == len(grants) and not config["personal"]:
                    expect(mac, "Mac", rb"fixture-reconnect renewed-proof")
                    print("workspace automatic reconnect=ok", flush=True)
                expect(mac, "Mac", f"fixture-session {number} {rights} {int(quick)}".encode())
                if number != len(grants):
                    read_status(win, False, marker=f"fixture-returned {number}".encode())
                print(f"workspace session={number} rights={rights} direct_entry={quick} proof=ok",
                      flush=True)
            expect(mac, "Mac", rb"PASS\s+: ViewerTests::accountSessions\(\)")
            read_status(win, False)
            require(mac.wait(5) == 0, "viewer teardown")
        finally:
            if mac.poll() is None:
                mac.terminate()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", help="SSH-home-relative path to win_workspace_test.exe")
    parser.add_argument("qt_bin", help="SSH-home-relative path to Qt/bin")
    parser.add_argument("--scenario", choices=["accept", "deny", "assist", "assist-deny", "assist-watch", "expire", "interrupt", "reconnect", "view-control", "pair-again", "personal"],
                        action="append", help="repeatable, timeouts and interruption are opt-in")
    parser.add_argument("--linux-controller", nargs=2, metavar=("QA_ROOT", "SHA256"),
                        help="use a verified private Linux service over SSH")
    args = parser.parse_args()
    if args.linux_controller and "interrupt" in (args.scenario or []):
        parser.error("interrupt suspends only our local disposable service")
    for scenario in args.scenario or ["deny", "accept", "assist", "assist-deny"]:
        run(args.server.resolve(strict=True), args.viewer.resolve(strict=True),
            args.host, args.qt_bin, scenario, args.linux_controller)


if __name__ == "__main__":
    main()
