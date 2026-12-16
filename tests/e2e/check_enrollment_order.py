"""Reproduce a viewer-first login with disposable loopback-only accounts."""

import argparse
import json
import os
from pathlib import Path
import secrets
import subprocess
import time

from check_workspace_account import controller, require


def check(server, viewer, case):
    # The client credentials never appear in arguments, output or files.
    with controller(server, None) as (request, setup, _):
        info = request("/v1/info")
        require(info["origin"].startswith("http://127.0.0.1:"), "expected loopback")
        login = {"login": "qaaccount", "password": secrets.token_urlsafe(32)}
        request("/v1/setup", {**login, "code": setup})
        config = dict(login, origin=info["origin"], pin=info["public_key"])
        env = {k: v for k, v in os.environ.items() if not k.startswith(("ZP_", "QTEST_"))}
        env.update(QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
                   QTEST_FUNCTION_TIMEOUT="30000", ZP_ACCOUNT_FIXTURE="1",
                   ZP_TEST_ACCOUNT_LIVE="1", ZP_TEST_PAIR_TOKEN=secrets.token_hex(3),
                   ZP_TEST_ACCOUNT_ROUNDS="0", ZP_TEST_ACCOUNT_ONCE="1")
        start = time.monotonic()
        trial = subprocess.run([str(viewer), case, "-o", "-,txt"], timeout=15,
                               input=json.dumps(config) + "\n", text=True,
                               capture_output=True, env=env)
        elapsed = time.monotonic() - start
        evidence = trial.stdout + trial.stderr
        require(trial.returncode == 1 and evidence.count("FAIL!") == 1 and
                f"FAIL!  : ViewerTests::{case}()" in evidence and
                "Viewer already online. Sign in on Windows first" in evidence and
                "Totals: 2 passed, 1 failed, 0 skipped" in evidence,
                f"{case} did not reject a viewer-first login")
        require(all(k not in evidence for k in ("qa-public ", "fixture-key ", " PAIR ",
                                                'ICE "', login["password"], setup)),
                "unexpected peer activity or disclosure")
        print(f"{case} rejected viewer-first enrollment in {elapsed:.2f}s")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("viewer", type=Path)
    args = parser.parse_args()
    for name in ("liveAccount", "accountSessions"):
        check(args.server.resolve(), args.viewer.resolve(), name)
