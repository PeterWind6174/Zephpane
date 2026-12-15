"""Cross-check liveAccount logs without printing identifiers, keys or desktop data."""

import argparse
import json
import math
from pathlib import Path
import re
import statistics
import sys

from ice_evidence import trial_routes


def require(ok, message):
    if not ok:
        raise ValueError(message)


def verify(mac, host, probe, relay, rounds=10, udp=False):
    require(1 <= rounds <= 100 and (not udp or relay), "invalid trial parameters")
    route = "relay/udp" if udp else "relay/tcp" if relay else "host/udp"
    require("FAIL!" not in mac and "PASS   : ViewerTests::liveAccount()" in mac
            and mac.count(" PAIR ") == 1, "must pass with one initial pairing")
    require("waiting for link true" not in mac and "link-stalled" not in host,
            "input heartbeat stalled")
    pulses = list(re.finditer(r"live-pulse (\d+) max-gap-ms (\d+) timeouts (\d+) recovered (\d+)", mac))
    hosts = re.split(r"(?m)^stop=viewer-quit\s*$", host)
    require(len(pulses) == mac.count("live-account ") == rounds + 1 and len(hosts) == rounds + 2
            and "grants=" not in hosts[-1],
            "expected first authorization and all completed reconnects")
    elapsed, begin, inputs, gaps, denied, alternate = [], 0, 0, [], 0, 0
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
        paths = trial_routes(viewer, pc)
        remote = re.findall(r"(?m)^ICE (\S+)", pc)
        # TCP can precede the UDP nomination. In this mode both endpoints
        # must still use TURN throughout and finish on a matching UDP pair.
        allowed = {route, "relay/tcp"} if udp else {route}
        require(paths[-1] == remote[-1] == route and set(paths + remote) <= allowed,
                "unexpected path")
        alternate += int(len(set(paths + remote)) > 1)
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
            denied += 1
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
    return dict(ice=route, reconnects=len(elapsed), watch_denied=denied, markers=inputs,
                sessions_with_route_change=alternate,
                first_layer_min_ms=min(elapsed), first_layer_max_ms=max(elapsed),
                first_layer_median_ms=statistics.median(elapsed),
                first_layer_p95_ms=sorted(elapsed)[math.ceil(len(elapsed) * .95) - 1],
                max_probe_gap_ms=max(gaps))


def timings(mac, rounds):
    """Summarize closed-loop stages without mixing the two monotonic clocks."""
    values = re.findall(r"(?m)startup-ms (\d+) (\{[^\r\n]+\})\s*$", mac)
    require([int(i) for i, _ in values] == list(range(rounds + 1)), "missing or stale timings")
    data = [json.loads(raw) for _, raw in values[1:]]
    # 'display' is the earliest useful track. first-layer in verify() waits
    # for the particular test target. Neither implies glass-to-glass latency.
    metrics = {}

    def record(name, value):
        require(type(value) is int and 0 <= value <= 120000, "invalid time for " + name)
        metrics.setdefault(name, []).append(value)

    for i, stamp in enumerate(data, 1):
        require(isinstance(stamp, dict), "invalid timing document")
        previous = 0
        for stage in ("request", "pending", "authorized", "peer", "verified",
                      "granted", "decoded", "display"):
            value = stamp.get(stage)
            record(stage, value)
            record("step_" + stage, value - previous)
            previous = value
        record("route", stamp.get("route"))
        for who in ("hostPeer", "viewerPeer"):
            # Very short sessions may finish before the first host stats.
            if who == "hostPeer" and who not in stamp:
                continue
            peer = stamp.get(who)
            require(isinstance(peer, dict), "missing peer times")
            for field in ("gather", "local", "remote", "channel", "verified"):
                record(who + "_" + field, peer.get(field))
            if who == "hostPeer" and "submit" in peer:
                record("host_capture", peer.get("capture"))
                record("host_submit", peer["submit"])
                record("host_capture_to_submit", peer["submit"] - peer["capture"])
        if i % 4 in (2, 3):
            require("ack" not in stamp, "watch input accepted")
            record("watch_rejected", stamp.get("rejected"))
        elif not i % 2:
            require("rejected" not in stamp, "office input rejected")
            record("first_ack", stamp.get("ack"))
            record("input", stamp.get("input"))
            record("input_to_ack", stamp["ack"] - stamp["input"])
    return {key: dict(n=len(v), median=statistics.median(v),
                      p95=sorted(v)[math.ceil(len(v) * .95) - 1], maximum=max(v))
            for key, v in metrics.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["direct", "relay", "relay-udp"])
    parser.add_argument("--rounds", type=int, default=10)
    parser.add_argument("--timings", action="store_true", help="verify optional startup traces")
    parser.add_argument("logs", nargs=3, type=Path, metavar="LOG",
                        help="Mac log, Windows host log and Windows probe log")
    args = parser.parse_args()
    try:
        texts = [file.read_text(encoding="utf-8-sig", errors="replace") for file in args.logs]
        result = verify(*texts, relay=args.mode != "direct", rounds=args.rounds,
                        udp=args.mode == "relay-udp")
        if args.timings:
            result["timings_ms"] = timings(texts[0], args.rounds)
        print(json.dumps(result, sort_keys=True))
    except (OSError, ValueError) as error:
        print("FAIL:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
