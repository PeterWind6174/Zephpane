"""Native account, signaling and media test with temporary self-hosted instances.

Only synthetic fixture images cross a loopback interface. No GUI credentials,
desktop capture, external networking, setup files or persistent identities.
"""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import secrets
import select
import subprocess
import sys
import tempfile
import time

from check_relay import relay

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "server" / "deploy"))
from smoke import cli, instance, require


class Desk:
    def __init__(self, path, role, config):
        self.process = subprocess.Popen(
            [path, role], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            bufsize=0)
        self.role, self.state, self.events = role, {}, []
        self.write(json.dumps(config))

    def write(self, data):
        self.process.stdin.write(data.encode() + b"\n")

    def pump(self, action=None):
        if self.has("stop") or self.has("error"):
            return
        self.write(action if action == "verify-route" else json.dumps(action) if action else "")
        while True:
            if not select.select([self.process.stdout], [], [], 12)[0]:
                raise RuntimeError("fixture stall")
            row = self.process.stdout.readline().decode().strip()
            require(row, f"{self.role} exited {self.process.poll()}")
            if row == ".":
                break
            if row.startswith("json "):
                self.state = json.loads(row[5:])
                if self.state["state"] == "action-error":
                    raise RuntimeError("command: " + self.state["reason"])
            else:
                self.events.append(row)

    def has(self, kind):
        return any(line.split(" ")[0] == kind for line in self.events)

    def event(self, kind):
        return next(line for line in self.events if line.split(" ")[0] == kind)

    def wait(self, check, other=None, allow_error=False):
        limit = time.monotonic() + 36
        while not check():
            if time.monotonic() > limit:
                raise RuntimeError("timeout at " + self.role + " " + self.state.get("state", "-"))
            for side in (self, other):
                if side:
                    side.pump()
                    if not allow_error:
                        if side.has("error"):
                            raise RuntimeError(side.role + ": " + side.event("error"))
                        if side.has("stop"):
                            raise RuntimeError(side.role + ": " + side.event("stop"))
            time.sleep(0.025)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.process.poll() is None:
            try:
                self.write("quit")
                self.process.wait(5)
            except BrokenPipeError:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.process.stdin.close()
        self.process.stdout.close()


def run(server, peer, port, secret, temporary, via, hold=0):
    with tempfile.TemporaryDirectory(prefix="zp-selfhost-") as tmp:
        directory = Path(tmp) / "instance"
        cli(server, directory, "init")
        report = secrets.token_urlsafe(32)
        digest = base64.urlsafe_b64encode(hashlib.sha256(report.encode()).digest()).decode().rstrip("=")
        node = {"id": "local", "secret": secret, "report_hash": digest,
                "urls": [f"turn:127.0.0.1:{port}?transport=udp"]}
        config = directory / "config.json"
        config.touch(mode=0o600, exist_ok=False)
        config.write_text(json.dumps({"nodes": [node]}))
        with instance(server, directory) as req:
            info = req("/v1/info")
            base = {"origin": info["origin"], "pin": info["public_key"], "mode": via,
                    "node": "local" if via == "relay" else "", "rights": 31}
            creds = {"login": "alpha", "password": secrets.token_urlsafe(32)}
            admin = req("/v1/setup", {**creds, "code": (directory / "setup.key").read_text().strip()})
            token = admin["token"]
            def admin_op(op, **args):
                return req("/v1/admin", {"op": op, **args}, token)

            admin_op("node", id="local", limits={"enabled": True, "sessions": 1,
                                                 "kbps": 15000, "quota": 99999999})
            helper = creds
            if temporary:
                helper = {"login": "beta", "password": secrets.token_urlsafe(32)}
                invite = admin_op("invite")
                req("/v1/register", {**helper, "code": invite["code"]})

            with Desk(peer, "host", {**base, **creds, "pin": secrets.token_urlsafe(32)}) as bad:
                bad.wait(lambda: bad.has("error"), allow_error=True)
                require(bad.event("error") == "error pin", "issuer mismatch")
            with Desk(peer, "host", {**base, **creds}) as host:
                host.wait(lambda: host.state.get("state") == "online")
                with Desk(peer, "viewer", {**base, **helper}) as viewer:
                    cmd = {"op": "connect", "host": host.state["device"]}
                    if temporary:
                        host.pump({"op": "assist"})
                        host.wait(lambda: bool(host.state.get("assist")), viewer)
                        cmd["code"] = host.state["assist"]["code"]
                    else:
                        viewer.wait(lambda: viewer.state.get("state") == "pending" and
                                    len(host.state["devices"]) == 2, host)
                        host.pump({"op": "approve", "device": viewer.state["device"],
                                   "key": viewer.state["key"]})
                    viewer.wait(lambda: viewer.state.get("state") == "online", host)
                    req("/v1/report", {"node": "local", "at": int(time.time()),
                                       "bytes": 0, "load": 50, "healthy": True}, report)
                    viewer.pump(cmd)
                    host.wait(lambda: bool(host.state.get("incoming")), viewer)
                    incoming = host.state["incoming"]
                    require(incoming["temporary"] == temporary and
                            incoming["public_key"] == viewer.state["key"], "wrong requesting key")
                    require(not host.has("grant") and not viewer.has("grant"), "no early access")
                    host.pump({"op": "accept", "session": incoming["id"]})
                    viewer.wait(lambda: viewer.has("ack"), host)
                    want = "grant 15 1" if temporary else "grant 31 0"
                    require(host.event("grant") == viewer.event("grant") == want, "wrong ceiling")
                    require(host.event("pair") == viewer.event("pair"), "pair mismatch")
                    route = "ice relay/udp" if via == "relay" else "ice host/udp"
                    def routes(side):
                        return [line for line in side.events if line.startswith("ice ")]

                    # During automatic discovery a provisional pair can carry the
                    # first handshake. Require both ends to settle on direct, then
                    # deliver a second, different video frame over the final pair.
                    start = time.monotonic()
                    stable, previous = start, None
                    while time.monotonic() - start < 8:
                        for side in (host, viewer):
                            side.pump()
                            require(not side.has("error") and not side.has("stop"),
                                    "route selection interrupted")
                        history = [routes(host), routes(viewer)]
                        if history != previous:
                            print(f"{via} candidates={history}", flush=True)
                            previous, stable = history, time.monotonic()
                        if (time.monotonic() - stable >= 1.5 and
                                all(rows and rows[-1] == route for rows in history)):
                            break
                        time.sleep(0.04)
                    else:
                        raise RuntimeError(f"wrong route for {via}, expected {route}: {history}")
                    host.pump("verify-route")
                    viewer.wait(lambda: viewer.has("verified"), host)
                    for side in (host, viewer):
                        hops = routes(side)
                        require(hops[-1] == route and (via == "auto" or set(hops) == {route}),
                                f"route changed during content check: {hops}")
                    require(host.has("received") and viewer.has("video"), "missing data")
                    if hold:
                        # Exercise the 300-second device grant renewal. A
                        # persistent stale connection is not a successful test.
                        until = time.monotonic() + hold
                        while time.monotonic() < until:
                            for side in (host, viewer):
                                side.pump()
                                require(not side.has("stop") and not side.has("error"),
                                        "unexpected disconnect during renewal")
                            time.sleep(0.075)
                        print(f"active for {hold}s with device renewal", flush=True)
                    if temporary:
                        admin_op("end", session=incoming["id"])
                    else:
                        admin_op("revoke", device=viewer.state["device"])
                    viewer.wait(lambda: viewer.has("stop") and host.has("stop"), host, True)
                    require(any(d.event("stop") == "stop account-closed" for d in (host, viewer)),
                            "lost authorization")
                    print(f"{via} temporary={temporary} {route} signed=yes video=160x90 ack=ok "
                          f"{want} revoked=both", flush=True)


def main():
    parser = argparse.ArgumentParser()
    for name in ["server", "service_test", "turnserver"]:
        parser.add_argument(name, type=Path)
    parser.add_argument("--renew", action="store_true")
    args = parser.parse_args()
    server = args.server.resolve(strict=True)
    app = args.service_test.resolve(strict=True)
    with relay(args.turnserver) as (port, secret):
        run(server, app, port, secret, False, "direct", 625 if args.renew else 0)
        run(server, app, port, secret, False, "auto")
        run(server, app, port, secret, True, "relay")


if __name__ == "__main__":
    main()
