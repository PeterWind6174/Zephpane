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


def switch_timings(viewer, host, count):
    require(0 <= count <= 100 and count % 2 == 0, "expected paired switches")
    frames = re.findall(r"view-switch (\d+) (\w+) epoch (\d+) first-layer-ms (\d+)", viewer)
    epochs = re.findall(r"(?m)^op=\d+ source=0 geom=0 action=mode ok=1 target=0 epoch=(\d+)", host)
    require(len(frames) == count and len(epochs) >= count, "missing view switches")
    times = {"desktop": [], "fusion": []}
    previous = 0
    for i, (seq, mode, epoch, duration) in enumerate(frames):
        require(int(seq) == i + 1 and mode == ("desktop", "fusion")[i % 2] and
                int(epoch) > previous and epoch == epochs[i] and 0 <= int(duration) <= 16000,
                "display and host switch do not match")
        previous = int(epoch)
        times[mode].append(int(duration))
    return {mode: {"n": len(values), "median": statistics.median(values),
                   "p95": sorted(values)[math.ceil(len(values) * .95) - 1],
                   "maximum": max(values)} for mode, values in times.items() if values}


def sender_intervals(host, groups, wheels):
    """Match a wheel workload to its own publication, never to a background track.

    The outbound RTP delay is a lifetime total over packets, not frame latency.
    Retain the peak *interval mean* separately before and after the first wheel
    log entry. Stats are asynchronous, so neither is a per-event observation.
    """
    publications, samples, runs = {}, {}, {}
    for line in host.splitlines():
        source = re.match(r"source=(\d+) track=(\d+) geometry=(\d+)\b", line)
        if source:
            publications[source[1]] = source[2], source[3]
        wheel = re.match(r"op=\d+ source=(\d+) geom=(\d+) action=wheel ok=1 target=\d+\b", line)
        if wheel:
            track, grid = publications.get(wheel[1], (None, None))
            require(track and grid == wheel[2], "wheel has no matching publication")
            runs[track] = runs.get(track, 0) + 1
        if not line.startswith("video_sender="):
            continue
        found = re.findall(r"(\w+)=(-?\d+)(?=\s|$)", line)
        values = dict(found)
        require(len(found) == len(values) and
                all(k in values for k in ("video_sender", "avc", "packets", "queue_us",
                                          "target_kbps", "tick_ms")),
                "missing or duplicate sender counter")
        key = values["video_sender"]
        row = {k: int(v) for k, v in values.items()}
        row["after"] = key in runs
        samples.setdefault(key, []).append(row)
    require(len(runs) == len(groups) and all(n == wheels for n in runs.values()),
            "wheel groups and publications differ")
    result = []
    for track, group in zip(runs, groups):
        points = samples.get(track, [])
        require(len(points) >= 2 and all(
            p["packets"] > 0 and p["queue_us"] >= 0 and
            p["avc"] == int(group["codec"] == "H264") for p in points),
            "unavailable or mismatched sender statistics")
        before, after = [], []
        for prev, current in zip(points, points[1:]):
            packets = current["packets"] - prev["packets"]
            delay = current["queue_us"] - prev["queue_us"]
            require(current["tick_ms"] > prev["tick_ms"] and packets >= 0 and
                    delay >= 0 and (packets or not delay), "sender counter reset")
            if packets:
                bucket = after if current["after"] else before
                bucket.append(round(delay / packets / 1000, 3))
        require(after, "no sender updates after wheel input")
        targets = [p["target_kbps"] for p in points if p["target_kbps"] > 0]
        result.append(dict(intervals=len(before) + len(after),
                           peak_interval_mean_before_ms=max(before, default=None),
                           peak_interval_mean_after_ms=max(after),
                           min_target_kbps=min(targets, default=None)))
        # Older traces only report RTP. Require a complete, monotonic chain
        # once any of the local counters appears. The clocks are independent,
        # so a single interval with no encode does not prove a dropped frame.
        counters = ("captured", "pushed", "repeated", "encoded", "sent")
        if any(k in p for p in points for k in counters[:3]):
            require(all(all(k in p and p[k] >= 0 for k in counters) and
                        p["pushed"] <= p["captured"] for p in points),
                    "incomplete sender pipeline")
            periods = []
            for prev, current in zip(points, points[1:]):
                delta = {key: current[key] - prev[key] for key in counters}
                require(min(delta.values()) >= 0, "sender pipeline reset")
                if current["after"]:
                    periods.append(delta)
            result[-1]["pipeline"] = {
                **{k: sum(p[k] for p in periods) for k in counters},
                "intervals": len(periods),
                "submitted_without_encode": sum(
                    p["pushed"] + p["repeated"] > 0 and not p["encoded"] for p in periods),
            }
    return result


def scroll_policy(block, mode, updates):
    """Do not label a profile until its negotiated cap and update samples agree."""
    settings = re.search(r' kbps (\d+) profile "(\w+)" cap (30|60)\s*$', block.splitlines()[0])
    require(settings and settings[2] in ("balanced", "office", "smooth", "custom", "original", "auto"),
            "missing video profile")
    kbps, profile, fps = int(settings[1]), settings[2], int(settings[3])
    labels = re.findall(r'wheel-update (\w+) (\w+) \d+ ', block)
    require(0 < kbps <= 64000 and updates and
            labels == [(profile, mode)] * len(updates) and
            len(labels) == block.count("wheel-update ") and
            all(item.get("kbps") == kbps and item.get("fps") == fps for item in updates),
            "inconsistent scroll profile or negotiated limits")
    return dict(profile=profile, kbps_cap=kbps)


def office_motion(viewer, host, route, settings, before, switches=0):
    from check_trusted_live import compare_block, cuts, operations

    groups, samples, wheels = settings
    require(4 <= groups <= 20 and not groups % 4 and 10 <= samples <= 300
            and 30 <= wheels <= 240, "invalid office test dimensions")
    blocks = cuts(viewer, "compare-start ")
    require(len(blocks) == groups, "missing office workloads")
    actions = operations(viewer, host)
    require(all(ok for _, ok in actions) and
            sum(name == "wheel" for name, _ in actions) == groups * wheels and
            sum(name == "mode" for name, _ in actions) == groups - 1 + switches and
            sum(name == "text" for name, _ in actions) == before + groups * (samples + 6),
            "incomplete office operations")
    rows, rendered = [], []
    for i, block in enumerate(blocks):
        mode = ("single", "desktop", "multi", "desktop")[i % 4]
        header = block.splitlines()[0]
        codec = re.search(r'"video/(H264|VP8)"', header)
        require(codec, "missing codec")
        row = compare_block(block, mode, samples, wheels, route, codec[1])
        updates = [json.loads(raw) for raw in re.findall(
            r'wheel-update \w+ \w+ \d+ (\{[^\r\n]+\})', block)]
        require(updates and all(type(u) is dict and u.get("fps") in (30, 60)
                                for u in updates), "missing frame-rate samples")
        row.update(codec=codec[1], fps_cap=updates[0]["fps"])
        require(all(u["fps"] == row["fps_cap"] for u in updates), "changed frame cap")
        if "wheel_inputs" in row:
            row.update(scroll_policy(block, mode, updates))
        rows.append(row)
        rendered.append({int(n) for n in re.findall(r'wheel-layer "\w+" (\d+)', block)})
    require(len({"wheel_inputs" in row for row in rows}) == 1,
            "mixed presence of scroll timelines")
    require(viewer.count("wheel-quality") in (0, len(rows)) and
            viewer.count("wheel-quality") == sum("marker_quality" in row for row in rows),
            "incomplete scroll quality records")
    return rows, rendered


def verify(mac, host, probe, relay, rounds=10, udp=False, office=None, switches=0,
           desktop_return=False, single_use=False, sender=False):
    require(not switches or office, "switches require an office workload")
    require(not sender or office, "sender statistics require an office workload")
    require(not desktop_return or (relay and rounds == 4 and not office),
            "desktop return requires four relay reconnects without an office workload")
    if desktop_return:
        from check_desktop_return import check_probe as check_return_probe, transition
        require(mac.count("Totals: 3 passed, 0 failed, 0 skipped") == 1 and
                not re.search("QFATAL|desktopUnavailable|desktopTimeout", mac),
                "failed desktop return trial")
    require(mac.count("desk-await ") == (2 if desktop_return else 0)
            and host.count("desktop=waiting") == (2 if desktop_return else 0),
            "unexpected desktop return count")
    require((rounds == 0 if single_use else 1 <= rounds <= 100) and (not udp or relay),
            "invalid trial parameters")
    require(mac.count("live-single-use ") == (2 if single_use else 0),
            "unexpected single-use trial")
    if single_use:
        require(mac.count("live-single-use approved") ==
                mac.count("live-single-use closed host-offline") == 1
                and mac.count("Totals: 3 passed, 0 failed, 0 skipped") == 1
                and mac.count("live-pulse ") == 1
                and mac.index("live-single-use approved") < mac.index("live-pulse ") <
                mac.index("live-single-use closed")
                and re.findall(r"^(?:consent|peer|grants|stop)=\S+", host, re.M) ==
                ["consent=pending", "peer=verified", "grants=15", "consent=approved",
                 "stop=viewer-quit"], "missing or invalid single-use approval")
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
    rows_office, rendered, returns = [], [], []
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
        if desktop_return and i and not watch:
            require(re.findall(r"^(?:consent|peer|grants|desktop)=\S+", pc, re.M) ==
                    ["consent=pending", "peer=verified", "grants=15", "consent=approved",
                     "desktop=waiting", "desktop=ready", "desktop=resumed"],
                    "mismatched authorization or interruption")
            returns.append(transition(viewer, pc, len(returns), view, int(layer), route,
                                      expect_feedback=True, initial_marks=13))
            inputs += 1
            continue
        require(not re.search(r"\b(?:desk-\w+|startup desktop\w+)", viewer) and
                not re.search(r"^desktop=", pc, re.M), "unexpected desktop transition")
        sent = re.findall(r'^op=(\d+) .*?action=(text|mode) ok=(\d)', pc, re.M)
        replies = re.findall(r'op (\d+) "(text|mode)" (true|false)', viewer)
        require(sent == [(op, name, "1" if ok == "true" else "0") for op, name, ok in replies]
                and len({op for op, _, _ in sent}) == len(sent),
                "missing, repeated or mismatched operation acknowledgements")
        count = 13 if relay and not i else 1 if fusion else 0
        if office and not i:
            durations = switch_timings(viewer, pc, switches)
            rows_office, rendered = office_motion(viewer, pc, route, office, count, switches)
            if sender:
                for row, sample in zip(rows_office, sender_intervals(pc, rows_office, office[2])):
                    row["sender"] = sample
            count += office[0] * (office[1] + 6)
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
    if desktop_return:
        views = ["desktop", "standard"]
        require([row["view"] for row in returns] == views and len(markers) == inputs == 15,
                "incomplete desktop return workload")
        check_return_probe(mac, probe, views, initial_marks=13)
    elif office:
        from check_trusted_live import check_probe
        before = 13 if relay else 1
        after = inputs - before - office[0] * (office[1] + 6)
        check_probe(probe, *office, 0, rendered, before=before, after=after)
    else:
        require(len(markers) == inputs and all(
            re.fullmatch(r"window=A marker=L foreground=1 shift=0 tick=\d+", line)
            for line in markers) and probe.count("destroyed=A") == 1,
            "wrong window or incomplete desktop marker evidence")
    reconnect_summary = (dict(first_layer_min_ms=min(elapsed), first_layer_max_ms=max(elapsed),
                              first_layer_median_ms=statistics.median(elapsed),
                              first_layer_p95_ms=sorted(elapsed)[math.ceil(len(elapsed) * .95) - 1])
                         if elapsed else {"single_use": True})
    return dict(ice=route, reconnects=len(elapsed), watch_denied=denied, markers=inputs,
                **({"returns": returns} if desktop_return else {}),
                **({"office": rows_office} if office else {}),
                **({"switch_ms": durations} if switches else {}),
                sessions_with_route_change=alternate,
                **reconnect_summary,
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
    parser.add_argument("--office", nargs=3, type=int, metavar=("GROUPS", "SAMPLES", "WHEELS"))
    parser.add_argument("--switches", type=int, default=0, help="additional paired view changes")
    parser.add_argument("--timings", action="store_true", help="verify optional startup traces")
    parser.add_argument("--sender", action="store_true",
                        help="match optional ZP_TRACE_TIMING sender counters to the wheel groups")
    parser.add_argument("--desktop-return", action="store_true",
                        help="verify two operator-triggered ordinary desktop returns")
    parser.add_argument("--single-use", action="store_true",
                        help="require a single manually approved session with --rounds 0")
    parser.add_argument("logs", nargs=3, type=Path, metavar="LOG",
                        help="Mac log, Windows host log and Windows probe log")
    args = parser.parse_args()
    if (args.desktop_return or args.single_use) and args.timings:
        parser.error("reconnect timing requires an ordinary trusted trial")
    try:
        texts = [file.read_text(encoding="utf-8-sig", errors="replace") for file in args.logs]
        result = verify(*texts, relay=args.mode != "direct", rounds=args.rounds,
                        udp=args.mode == "relay-udp", office=args.office, switches=args.switches,
                        desktop_return=args.desktop_return, single_use=args.single_use,
                        sender=args.sender)
        if args.timings:
            result["timings_ms"] = timings(texts[0], args.rounds)
        print(json.dumps(result, sort_keys=True))
    except (OSError, ValueError) as error:
        print("FAIL:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
