"""Cross-check liveAccount logs without printing identifiers, keys or desktop data."""

import argparse
import json
from pathlib import Path
import re
import sys

from ice_evidence import trial_routes


def require(ok, message):
    if not ok:
        raise ValueError(message)


def verify(mac, host, probe, relay):
    route = "relay/tcp" if relay else "host/udp"
    require("FAIL!" not in mac and "PASS   : ViewerTests::liveAccount()" in mac
            and mac.count(" PAIR ") == 1, "must pass with one initial pairing")
    require("waiting for link true" not in mac and "link-stalled" not in host,
            "input heartbeat stalled")
    pulses = list(re.finditer(r"live-pulse (\d+) max-gap-ms (\d+) timeouts (\d+) recovered (\d+)", mac))
    hosts = re.split(r"(?m)^stop=viewer-quit\s*$", host)
    require(len(pulses) == mac.count("live-account ") == 11 and len(hosts) == 12
            and "grants=" not in hosts[-1],
            "expected first authorization and ten completed reconnects")
    elapsed, begin, inputs, gaps = [], 0, 0, []
    for i, pulse in enumerate(pulses):
        viewer = mac[begin:pulse.start()]
        begin = pulse.end()
        pc = hosts[i]
        watch = i % 4 in (2, 3)
        fusion = i % 2 == 0
        view = "standard" if fusion else "desktop"
        rows = re.findall(r'live-account (\d+) (\w+) watch (\w+) open-ms (\d+) '
                          r'first-layer-ms (\d+) route "([^"]+)"', viewer)
        require(len(rows) == 1, "missing or duplicate first layer")
        n, kind, flag, opened, layer, actual = rows[0]
        require((int(n), int(pulse[1]), kind, flag, actual) ==
                (i, i, view, str(watch).lower(), route), "wrong order, mode or route")
        require(0 < int(opened) <= int(layer) and (i == 0 or int(layer) - int(opened) <= 20000),
                "invalid first layer timing")
        if i:
            elapsed.append(int(layer))
        require(not int(pulse[3]) and not int(pulse[4]), "recovered input timeout")
        gaps.append(int(pulse[2]))
        require(set(trial_routes(viewer, pc)) == {route}
                and set(re.findall(r"(?m)^ICE (\S+)", pc)) == {route}, "unexpected path")
        require(re.findall(r"(?m)^grants=(\d+)\s*$", pc) == ["3" if watch else "15"]
                and pc.count("consent=approved") == pc.count("peer=verified") == 1,
                "mismatched permission grant")
        sent = re.findall(r'^op=(\d+) .*?action=(text|mode) ok=(\d)', pc, re.M)
        replies = re.findall(r'op (\d+) "(text|mode)" (true|false)', viewer)
        require(sent == [(op, name, "1" if ok == "true" else "0") for op, name, ok in replies]
                and len({op for op, _, _ in sent}) == len(sent),
                "missing, repeated or mismatched operation acknowledgements")
        count = 13 if relay and not i else 1 if fusion else 0
        writes = re.findall(r"action=text ok=(\d) target=(\d+)", pc)
        observed = re.findall(r'op \d+ "text" (true|false)', viewer)
        if watch:
            require(writes == [("0", "0")] and observed == ["false"]
                    and "action=mode ok=1" in pc, "missing view-only refusal or switch")
        else:
            require(len(writes) == count and all(ok == "1" and int(target) > 0
                                                 for ok, target in writes)
                    and observed == ["true"] * count, "control writes did not match")
            inputs += count
    if relay:
        catalog = re.findall(r"live-catalog (\d+) icons (\d+)", mac)
        require(len(catalog) == 1 and 0 < int(catalog[0][1]) <= int(catalog[0][0]),
                "missing background icon delivery")
    markers = [line for line in probe.splitlines() if "marker=" in line]
    require(len(markers) == inputs and all(
        re.fullmatch(r"window=A marker=L foreground=1 shift=0 tick=\d+", line)
        for line in markers) and probe.count("destroyed=A") == 1,
        "wrong window or incomplete desktop marker evidence")
    return dict(ice=route, reconnects=len(elapsed), watch_denied=5, markers=inputs,
                first_layer_min_ms=min(elapsed), first_layer_max_ms=max(elapsed),
                max_probe_gap_ms=max(gaps))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["direct", "relay"])
    parser.add_argument("logs", nargs=3, type=Path, metavar="LOG",
                        help="Mac log, Windows host log and Windows probe log")
    args = parser.parse_args()
    try:
        texts = (file.read_text(encoding="utf-8-sig", errors="replace") for file in args.logs)
        print(json.dumps(verify(*texts, relay=args.mode == "relay"), sort_keys=True))
    except (OSError, ValueError) as error:
        print("FAIL:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
