"""Cross-check ordinary desktop return using two private LAN test logs."""

import argparse
import json
from pathlib import Path
import re
import sys

from check_trusted_live import cuts, require
from ice_evidence import trial_routes


def verify(mac, host, views):
    require(1 <= len(views) <= 8 and set(views) <= {"standard", "desktop"},
            "invalid view sequence")
    require(mac.count("PASS   : ViewerTests::liveTrusted()") == 1 and
            mac.count("Totals: 3 passed, 0 failed, 0 skipped") == 1 and
            not re.search("FAIL!|QFATAL|desktopUnavailable|desktopTimeout", mac),
            "fixture did not complete")
    runs = cuts(mac, r"\bstartup start 0\b")
    servers = cuts(host, r"(?m)^ICE ")
    require(len(runs) == len(views) + 1 and len(servers) >= len(runs),
            "connection count mismatch")
    # Earlier completed pairings may share the isolated workspace. Require
    # exact address and port matches on both sides for this entire trial.
    servers = servers[-len(runs):]
    require('live-pair reverse false direct true' in runs[0], "missing direct pairing")
    result = []
    for index, (client, pc) in enumerate(zip(runs, servers), -1):
        require(trial_routes(client, pc) == ["host/udp"], "unexpected route")
        states = re.findall(r"^(?:consent|peer|grants|desktop|stop)=\S+", pc, re.M)
        expected = ["consent=pending", "peer=verified", "grants=15", "consent=approved"]
        if index >= 0:
            expected += ["desktop=waiting", "desktop=ready", "desktop=resumed"]
        require(states == expected + ["stop=viewer-quit"], "host state or grant mismatch")
        if index < 0:
            require("desk-" not in client, "unexpected pause during first pairing")
            continue
        view = views[index]
        opening = re.findall(
            rf'quick-session {index + 1} "{view}" watch false signed-beacon true '
            r'route "host/udp" open-ms (\d+) first-layer-ms (\d+) '
            r'connected true displayed true', client)
        require(len(opening) == client.count("quick-session") == 1,
                "missing signed quick entry")
        opened, first = map(int, opening[0])
        require(0 < opened <= first, "invalid opening time")
        events = re.findall(r"\b(?:desk-\w+|startup desktop\w+)", client)
        require(events == ["desk-await", "startup desktopWait", "desk-parked",
                           "startup desktopReady", "startup desktopRequested",
                           "startup desktopRestored", "desk-resumed"],
                "viewer transition order mismatch")
        times = [int(x) for x in re.findall(r"\bstartup desktop\w+ (\d+)", client)]
        require(len(times) == 4 and times == sorted(times), "invalid timestamps")
        wait, ready, requested, restored = times
        require(first <= wait and 400 <= ready - wait <= requested - wait < 120000
                and restored - requested < 10000, "invalid transition duration")
        before = re.search(rf'desk-await {index} "{view}" epoch (\d+)', client)
        parked = re.search(rf"desk-parked {index} (\d+)", client)
        require(before and parked and int(parked[1]) == int(before[1]) + 1,
                "old or missing session epoch")
        after = re.search(rf"desk-resumed {index} new-layer-ms (\d+) "
                          r'versions (\d+) (\d+) route "host/udp"', client)
        require(after and 0 < int(after[2]) < int(after[3]) <= 0xffffffff
                and 0 < int(after[1]) <= 20000 and restored - requested <= int(after[1]) + 1,
                "missing new frame or input generation")
        away = pc.split("desktop=waiting", 1)[1].split("desktop=resumed", 1)[0]
        require(not re.search(r"^(?:op=|grants=|release=|agent=)", away, re.M),
                "activity during desktop pause")
        result.append(dict(view=view, first_ms=first, wait_ms=ready - wait,
                           verify_ms=restored - requested, new_layer_ms=int(after[1]),
                           versions=list(map(int, after.group(2, 3)))))
    return dict(route="host/udp", returns=result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", type=Path)
    parser.add_argument("--views", default="standard,desktop")
    args = parser.parse_args()
    try:
        result = verify(args.viewer.read_text(encoding="utf-8"),
                        args.host.read_text(encoding="utf-8"), args.views.split(","))
    except (ValueError, OSError) as error:
        print("Incomplete desktop return:", error, file=sys.stderr)
        return 1
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
