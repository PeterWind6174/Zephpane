"""Exercise idle native clients against a disposable, briefly suspended server.

Only the child created by smoke.instance is paused. No system network settings,
existing service, clock, desktop or persistent device credentials are used.
"""
import argparse
from contextlib import contextmanager
from pathlib import Path
import secrets
import signal
import tempfile
import time

from check_service import Desk, cli, instance, require


@contextmanager
def suspended(process):
    require(process.poll() is None, "test instance already stopped")
    process.send_signal(signal.SIGSTOP)
    try:
        yield
    finally:
        process.send_signal(signal.SIGCONT)


def run(binary, peer, test):
    role = "viewer" if test == "viewer" else "host"
    with tempfile.TemporaryDirectory(prefix="zp-idle-") as tmp:
        root = Path(tmp) / "instance"
        cli(binary, root, "init")
        with instance(binary, root, with_process=True) as (req, child):
            info = req("/v1/info")
            account = {"login": "alpha", "password": secrets.token_urlsafe(32)}
            token = req("/v1/setup", {**account, "code": (root / "setup.key").read_text().strip()})["token"]
            base = {**account, "origin": info["origin"], "pin": info["public_key"],
                    "node": "", "mode": "direct", "rights": 31}
            with Desk(peer, role, base) as client:
                def online():
                    return client.state.get("state") == "online"

                client.wait(online)
                device, key = client.state["device"], client.state["key"]
                if role == "host":
                    client.pump({"op": "assist"})
                    client.wait(lambda: client.state.get("assist"))
                previous = client.state.get("assist")
                start = time.monotonic()
                with suspended(child):
                    if test == "write":
                        # The fate of an unacknowledged write is unknown. It
                        # must not enter the idle read retry path.
                        client.pump({"op": "cancel_assist"})
                    client.wait(lambda: client.state.get("state") == "offline" or client.has("error"),
                                allow_error=True)
                    if test == "write":
                        require(client.has("error") and client.event("error") == "error network"
                                and not client.has("grant") and time.monotonic() - start < 8,
                                "client retried a write")
                        print("write failed closed on first timeout, no grant")
                        return
                    if client.has("error"):
                        raise RuntimeError("first missed poll ended the idle login: " + client.event("error"))
                    require(client.state == {"state": "offline"} and not client.has("grant"),
                            "offline client retained an actionable identity or ticket")
                    offline = time.monotonic() - start
                    if test == "timeout":
                        client.wait(lambda: client.has("error"), allow_error=True)
                    elif test == "twice":
                        time.sleep(8.6)
                    elif test == "stale":
                        # Submit while the second read is in flight. The client
                        # must not apply it when that read eventually succeeds.
                        time.sleep(2.8)
                        client.pump({"op": "cancel_assist"})
                if test == "revoke":
                    req("/v1/admin", {"op": "revoke", "device": device}, token)
                    client.wait(lambda: client.has("error") or online(), allow_error=True)
                    require(client.has("error") and client.event("error") in ("error unauthorized", "error denied"),
                            "revoked login was not rejected")
                elif test == "timeout":
                    require(client.event("error") == "error network" and 20 <= time.monotonic() - start < 28,
                            "idle retry limit not enforced")
                else:
                    client.wait(online)
                    if test == "twice":
                        require(17 <= time.monotonic() - start < 22, "expected two missed polls")
                    require((client.state["device"], client.state["key"]) == (device, key),
                            "recovery changed the device")
                    if test == "stale":
                        until = time.monotonic() + 3
                        while time.monotonic() < until:
                            client.pump()
                            time.sleep(0.05)
                    require(client.state.get("assist") == previous, "a user command was lost or replayed")
                    if role == "host":
                        client.pump({"op": "cancel_assist"})
                        client.wait(lambda: not client.state.get("assist"))
                require(not client.has("grant"), "idle login gained authority")
                print(f"{test} offline={offline:.2f}s elapsed={time.monotonic() - start:.2f}s no-grant verified")


if __name__ == "__main__":
    cases = ["recover", "viewer", "twice", "timeout", "revoke", "stale", "write"]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("peer", type=Path)
    parser.add_argument("--only", choices=cases)
    args = parser.parse_args()
    for scenario in [args.only] if args.only else cases:
        run(args.server.resolve(strict=True), args.peer.resolve(strict=True), scenario)
