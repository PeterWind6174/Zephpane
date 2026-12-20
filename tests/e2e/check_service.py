"""Native account, signaling and media test with temporary self-hosted instances.

The default is entirely local. The optional Windows peer uses a dedicated
fixture over SSH with loopback forwards. No desktop capture, user credentials
or persistent device identities.
"""
import argparse
import contextlib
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
            path if isinstance(path, list) else [path, role],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            bufsize=0)
        self.role, self.state, self.events = role, {}, []
        self.write(json.dumps(config))

    def write(self, data):
        self.process.stdin.write(data.encode() + b"\n")

    def pump(self, action=None):
        if self.has("stop") or self.has("error"):
            return
        self.write(action if action in ("verify-route", "verify-late", "next-session") else json.dumps(action) if action else "")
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


def another_session(host, viewer, previous, seq, route):
    """Keep the signed login only. Each side generates a new media identity."""
    pair = host.event("pair")
    binding = "binding " + previous["binding"]
    require(binding == host.event("binding") == viewer.event("binding"), "unstable identity")
    identities = [(p.state["device"], p.state["key"]) for p in (host, viewer)]
    # Alternate the side that closes first. The other side may already have
    # noticed the remote disconnect when its local owner goes back to idle.
    for side in ((viewer, host) if seq % 2 else (host, viewer)):
        side.state, side.events = {}, []
        side.pump("next-session")
        require(side.events == ["returning"], "could not dispose of old session")
    host.wait(lambda: all(p.state.get("state") == "online" for p in (host, viewer)), viewer)
    require([(p.state["device"], p.state["key"]) for p in (host, viewer)] == identities,
            "unexpected re-enrollment")
    for side in (host, viewer):
        require(not side.state.get("incoming") and not side.has("grant") and
                not side.has("pair"), "previous invitation leaked")
    requested, saved = [(3, 15), (31, 3), (31, 15), (31, 31)][(seq-1) % 4]
    viewer.pump({"op": "connect", "host": host.state["device"],
                 "key": host.state["key"], "limit": requested})
    host.wait(lambda: bool(host.state.get("incoming")), viewer)
    incoming = host.state["incoming"]
    require(not incoming["temporary"] and incoming["id"] != previous["id"] and
            incoming["binding"] == previous["binding"] and
            incoming["public_key"] == viewer.state["key"], "wrong new request")
    require(not host.has("grant") and not viewer.has("grant"), "premature access")
    host.pump({"op": "accept", "session": incoming["id"], "limit": saved})
    viewer.wait(lambda: viewer.has("ack"), host)
    want = f"grant {requested & saved} 0"
    require(want == host.event("grant") == viewer.event("grant"), "wrong intersection")
    require(binding == host.event("binding") == viewer.event("binding"), "issuer changed")
    require(host.event("pair") == viewer.event("pair") != pair, "session challenge reused")
    host.wait(lambda: all(route in p.events for p in (host, viewer)), viewer)
    host.pump("verify-route")
    viewer.wait(lambda: viewer.has("verified"), host)
    print(f"next={seq} {want} new-proof=yes video=changed ack=ok", flush=True)
    return incoming


def run(server, peer, port, secret, temporary, via, hold=0, windows=None, outage=False,
        controller_host=None, repeat=0):
    transport = "tcp" if windows else "udp"
    with tempfile.TemporaryDirectory(prefix="zp-selfhost-") as tmp:
        directory = Path(tmp) / "instance"
        report = secrets.token_urlsafe(32)
        digest = base64.urlsafe_b64encode(hashlib.sha256(report.encode()).digest()).decode().rstrip("=")
        node = {"id": "local", "secret": secret, "report_hash": digest,
                "urls": [f"turn:127.0.0.1:{port}?transport={transport}"]}
        with contextlib.ExitStack() as controller, contextlib.ExitStack() as clients:
            if controller_host:
                from linux_service import linux_service
                req, setup = controller.enter_context(linux_service(*controller_host, [node]))
            else:
                cli(server, directory, "init")
                config = directory / "config.json"
                config.touch(mode=0o600, exist_ok=False)
                config.write_text(json.dumps({"nodes": [node]}))
                req = controller.enter_context(instance(server, directory))
                setup = (directory / "setup.key").read_text().strip()
            info = req("/v1/info")
            require(info.get("time_proof") is True, "expected signed time support")
            base = {"origin": info["origin"], "pin": info["public_key"], "mode": via,
                    "node": "local" if via == "relay" else "", "rights": 31}
            creds = {"login": "alpha", "password": secrets.token_urlsafe(32)}
            admin = req("/v1/setup", {**creds, "code": setup})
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
            host_app = peer
            if windows:
                from windows_service import windows_peer
                host_app = clients.enter_context(windows_peer(windows, info["origin"], port))
            with Desk(host_app, "host", {**base, **creds}) as host:
                host.wait(lambda: host.state.get("state") == "online")
                enrolled = time.monotonic()
                with Desk(peer, "viewer", {**base, **helper}) as viewer:
                    cmd = {"op": "connect", "host": host.state["device"]}
                    if temporary:
                        host.pump({"op": "assist"})
                        host.wait(lambda: bool(host.state.get("assist")), viewer)
                        cmd["code"] = host.state["assist"]["code"]
                    elif info.get("personal_devices") is True:
                        viewer.wait(lambda: viewer.state.get("state") == "online" and
                                    len(host.state["devices"]) == 2, host)
                        require(all(d["state"] == "active" for d in host.state["devices"]),
                                "same-account device was not enrolled")
                        require(not viewer.has("grant") and not host.has("grant"),
                                "enrollment is not a session grant")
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
                    route = f"ice relay/{transport}" if via == "relay" else "ice host/udp"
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
                    if outage:
                        # Stop just this disposable server. Leave the peers and
                        # test forwards alive to distinguish a lease timeout from
                        # a transport error or a persistent anonymous session.
                        controller.close()
                        host.wait(lambda: host.has("offline") and viewer.has("offline"), viewer)
                        print("test controller down, both endpoints offline", flush=True)
                    if hold or outage:
                        until = enrolled + 240 if outage else time.monotonic() + hold
                        while time.monotonic() < until:
                            for side in (host, viewer):
                                side.pump()
                                require(not side.has("stop") and not side.has("error"),
                                        "session stopped before the late content check")
                            time.sleep(0.075)
                        host.pump("verify-late")
                        viewer.wait(lambda: viewer.has("late-ack"), host)
                        require(viewer.has("late-video") and host.has("late-received"),
                                "no live control round trip after frame change")
                        require(all(routes(side)[-1] == route for side in (host, viewer)),
                                "route changed before late acknowledgement")
                        print(f"elapsed={time.monotonic()-enrolled:.2f}s "
                              f"offline={outage} late-video=ok late-ack=ok", flush=True)
                    if outage:
                        while not (host.has("stop") and viewer.has("stop")):
                            require(time.monotonic()-enrolled <= info["grant_seconds"]+1,
                                    "offline authorization exceeded first grant")
                            for side in (host, viewer):
                                side.pump()
                                require(not side.has("error"), "unexpected service error")
                            time.sleep(0.025)
                        elapsed = time.monotonic() - enrolled
                        require(info["grant_seconds"]-8 <= elapsed <= info["grant_seconds"]+1,
                                "not stopped at lease deadline")
                        require(any(d.event("stop") == "stop account-closed" for d in (host, viewer)),
                                "expected a lease timeout")
                        print(f"offline lease stopped both at {elapsed:.2f}s", flush=True)
                        return
                    if repeat and temporary:
                        require(not incoming.get("binding"), "guest identity remembered")
                        for side in (host, viewer):
                            side.pump("next-session")
                            require(side.has("one-time"), "temporary reuse")
                        print("temporary cannot return to lobby", flush=True)
                        return
                    for seq in range(1, repeat+1):
                        incoming = another_session(host, viewer, incoming, seq, route)
                        want = host.event("grant")
                    if temporary:
                        admin_op("end", session=incoming["id"])
                    else:
                        admin_op("revoke", device=viewer.state["device"])
                    viewer.wait(lambda: viewer.has("stop") and host.has("stop"), host, True)
                    require(any(d.event("stop") == "stop account-closed" for d in (host, viewer)),
                            "lost authorization")
                    print(f"host={host.event('stop')} viewer={viewer.event('stop')}", flush=True)
                    print(f"{via} temporary={temporary} {route} signed=yes video=160x90 ack=ok "
                          f"{want} revoked=both", flush=True)


def main():
    parser = argparse.ArgumentParser()
    for name in ["server", "service_test", "turnserver"]:
        parser.add_argument(name, type=Path)
    duration = parser.add_mutually_exclusive_group()
    duration.add_argument("--renew", action="store_true")
    duration.add_argument("--repeat", type=int, default=0, choices=range(1, 11),
                          help="end media and request a new signed session without login")
    duration.add_argument("--outage", action="store_true",
                          help="stop just the test controller and wait for signed expiry")
    parser.add_argument("--windows-host", metavar="RELATIVE_PATH",
                        help="use the dedicated service_test.exe on ssh win")
    parser.add_argument("--only", choices=("direct", "auto", "relay"))
    parser.add_argument("--linux-relay", nargs=2, metavar=("QA_ROOT", "SHA256"),
                        help="one-shot remote loopback coturn on ssh relay")
    parser.add_argument("--linux-controller", nargs=2, metavar=("QA_ROOT", "SHA256"),
                        help="one-shot isolated control plane on ssh relay")
    args = parser.parse_args()
    if (args.outage or args.renew) and args.only not in (None, "direct"):
        parser.error("long tests require direct mode")
    server = args.server.resolve(strict=True)
    app = args.service_test.resolve(strict=True)
    if args.linux_relay:
        from linux_relay import linux_relay
        provider = linux_relay(*args.linux_relay)
        if not args.windows_host:
            parser.error("the Linux loopback trial requires a TCP Windows companion")
    else:
        provider = relay(args.turnserver)
    with provider as (port, secret):
        modes = [args.only] if args.only else ["direct", "auto", "relay"]
        for mode in ["direct"] if args.outage else modes:
            run(server, app, port, secret, mode == "relay", mode,
                625 if args.renew and mode == "direct" else 0, windows=args.windows_host,
                outage=args.outage, controller_host=args.linux_controller, repeat=args.repeat)


if __name__ == "__main__":
    main()
