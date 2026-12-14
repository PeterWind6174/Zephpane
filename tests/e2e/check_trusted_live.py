"""Verify a liveTrusted LAN run from three private logs. Never print peer data."""

import argparse
import json
import math
from pathlib import Path
import re
import sys

from ice_evidence import trial_routes


def require(ok, message):
    if not ok:
        raise ValueError(message)


def cuts(text, start):
    positions = [m.start() for m in re.finditer(start, text)]
    return [text[a:b] for a, b in zip(positions, positions[1:] + [len(text)])]


def percentile(rows, p):
    return sorted(rows)[math.ceil(len(rows) * p / 100) - 1]


def operations(mac, host):
    """Match op numbers, targets and acceptance. Op numbers restart per session."""
    names = "text|wheel|mode|down|up|activate"
    seen = re.findall(rf'op (\d+) "({names})" (true|false) source (\d+)', mac)
    sent = re.findall(rf'^op=(\d+) source=(\d+) geom=\d+ action=({names}) '
                      r'ok=(\d+) target=(\d+) epoch=(\d+)', host, re.M)
    require(len({op for op, *_ in sent}) == len(sent), "duplicate operation")
    require(seen == [(op, name, "true" if ok == "1" else "false", source)
                     for op, source, name, ok, _, _ in sent], "acknowledgement mismatch")
    for _, source, name, ok, target, _ in sent:
        if name == "mode":
            require(source == target == "0" and ok == "1", "mode switch not accepted")
        elif ok == "1":
            require(source == target and int(target) > 0, "wrong input target")
        else:
            require(target == "0" and ok == "0", "bad refusal")
    return [(name, ok == "1") for _, _, name, ok, _, _ in sent]


def reconnects(mac, host):
    clients = cuts(mac, r'\bICE "')
    hosts = cuts(host, r"(?m)^ICE ")
    require(len(clients) == len(hosts) == 12, "expected initial, ten reconnects and comparison")
    times = []
    for i, (viewer, pc) in enumerate(zip(clients, hosts)):
        require(trial_routes(viewer, pc) == ["host/udp"], "not a direct LAN sample")
        watch = i <= 10 and i % 4 in (2, 3)
        require(re.findall(r"(?m)^grants=(\d+)\s*$", pc) == ["3" if watch else "15"]
                and pc.count("consent=approved") == pc.count("peer=verified") ==
                pc.count("stop=viewer-quit") == 1, "session grant or exit mismatch")
        if i:
            kind = "standard" if i == 11 or not i % 2 else "desktop"
            rows = re.findall(r'quick-session (\d+) "(\w+)" watch (\w+) signed-beacon true '
                              r'route "host/udp" open-ms (\d+) first-layer-ms (\d+) '
                              r'connected true displayed true', viewer)
            require(len(rows) == 1 and rows[0][:3] ==
                    (str(i), kind, str(watch).lower()), "wrong reconnect order, beacon or mode")
            opened, layer = map(int, rows[0][-2:])
            require(0 < opened <= layer <= 40000, "invalid reconnect timing")
            if i <= 10:
                times.append(layer)
        acks = operations(viewer, pc)
        if i < 11:
            expected = [("text", False), ("mode", True)] if watch else []
            require(acks == expected, "missing view-only refusal or unexpected input")
    return times, clients[-1], hosts[-1], acks


def compare_block(block, mode, count, wheels):
    header = block.splitlines()[0]
    active = 2 if mode == "multi" else 1
    require(header.startswith(f'compare-start "{mode}" "host/udp" ')
            and f"active {active} expected {active} " in header, "wrong workload")
    size = re.search(r'canvas (\d+) (\d+) rtp QVariant\(\w+, (\d+)\) '
                     r'QVariant\(\w+, (\d+)\)', header)
    require(size and size.groups()[:2] == size.groups()[2:] and int(size[1]) > 1000
            and int(size[2]) > 0, "unmatched display and stream dimensions")
    require(all(f'"{value}"' in header for value in ("video/H264", "MediaFoundation",
                                                    "VideoToolbox")), "codec mismatch")
    samples = re.findall(r'compare "(\w+)" (-?\d+) layer ([\d.]+) ack ([\d.]+) '
                         r'dispatch ([\d.]+)', block)
    require([(name, int(n)) for name, n, *_ in samples] ==
            [(mode, n) for n in range(-4, count)], "missing or repeated response")
    layers = []
    for _, n, layer, ack, sent in samples:
        require(0 < float(sent) <= float(layer) <= 5000 and 0 < float(ack) <= 5000,
                "invalid response time")
        if int(n) >= 0:
            layers.append(float(layer))
    summary = re.findall(r'compare-summary "(\w+)" (\d+) p50 ([\d.]+) '
                         r'p95 ([\d.]+) max ([\d.]+)', block)
    p50, p95 = percentile(layers, 50), percentile(layers, 95)
    require(len(summary) == 1 and summary[0][0] == mode and int(summary[0][1]) == count
            and list(map(float, summary[0][2:])) == [p50, p95, max(layers)],
            "inconsistent response percentiles")
    motion = re.findall(r'wheel-layer "(\w+)" (\d+) latency ([\d.]+) sent ([\d.]+) '
                        r'layer ([\d.]+)', block)
    serial, shown, delays = 0, [], []
    for name, n, delay, sent, layer in motion:
        require(name == mode and serial < int(n) <= wheels, "stale wheel sequence")
        require(0 <= float(sent) < float(layer) and 0 < float(delay)
                and abs(float(layer) - float(sent) - float(delay)) < 0.025
                and (not shown or float(layer) > shown[-1]), "invalid frame timing")
        serial = int(n)
        shown.append(float(layer))
        delays.append(float(delay))
    require(serial == wheels and len(shown) > 1, "incomplete wheel motion")
    stats = re.findall(r'wheel-summary "(\w+)" events (\d+) hz [\d.]+ frames (\d+) '
                       r'fps ([\d.]+) unreadable \d+ repeated \d+ p50 ([\d.]+) '
                       r'p95 ([\d.]+) max ([\d.]+)', block)
    fps = 1000 * (len(shown) - 1) / (shown[-1] - shown[0])
    require(len(stats) == 1 and stats[0][:3] == (mode, str(wheels), str(len(shown)))
            and abs(float(stats[0][3]) - fps) < 0.02
            and list(map(float, stats[0][4:])) ==
            [percentile(delays, 50), percentile(delays, 95), max(delays)],
            "inconsistent motion statistics")
    return dict(mode=mode, width=int(size[1]), height=int(size[2]), p50=p50, p95=p95,
                max_ms=max(layers), frames=len(shown), fps=round(fps, 2),
                wheel_p50=percentile(delays, 50), wheel_p95=percentile(delays, 95))


def check_probe(probe, groups, samples, wheels, idle):
    wanted = ["S"] if idle else []
    for _ in range(groups):
        wanted += ["L"] * (samples + 4) + ["W"] + list(range(1, wheels + 1)) + ["V"]
    events, ticks = [], []
    for line in probe.splitlines():
        if "marker=" in line:
            marker = re.fullmatch(r"window=A marker=([LSWV]) foreground=1 shift=0 tick=(\d+)", line)
            require(marker, "wrong window or marker")
            events.append(marker[1])
            ticks.append(int(marker[2]))
        elif "wheel=" in line:
            wheel = re.fullmatch(r"wheel=(\d+) delta=-120 tick=(\d+)", line)
            require(wheel, "unexpected wheel displacement")
            events.append(int(wheel[1]))
            ticks.append(int(wheel[2]))
    require(events == wanted and ticks == sorted(ticks), "wrong probe sequence")
    require(probe.count("destroyed=A") == probe.count("destroyed=B") == 1, "probe not closed")
    if idle:
        require(ticks[1] - ticks[0] >= idle * 1000 - 50, "short Windows idle interval")


def verify(mac, host, probe, idle=0, samples=50, wheels=240):
    require(0 <= idle <= 480 and 0 < samples <= 300 and 1 < wheels <= 255, "invalid test sizes")
    require("FAIL!" not in mac and "PASS   : ViewerTests::liveTrusted()" in mac
            and mac.count(" PAIR ") == 1 and mac.count("quick-complete 10") == 1
            and 'live-pair reverse false direct true days 7 route "host/udp"' in mac,
            "requires one initial pairing and ten successful reconnects")
    times, viewer, pc, acks = reconnects(mac, host)
    recovery = re.findall(r"heartbeat-recovery hold-ms (\d+) return-ms (\d+) "
                          r"generations (\d+) (\d+) stale-input-blocked true", viewer)
    require(len(recovery) == 1 and int(recovery[0][0]) >= 1900 and
            int(recovery[0][3]) > int(recovery[0][2]), "missing interruption test")
    require(re.findall(r"viewer input waiting for link (\w+)", mac) == ["true", "false"]
            and re.findall(r"input-version=\d+ paused=(\d) manual=0 link=(\d)", pc)
            == [("1", "1"), ("0", "0")], "unexpected pause or incomplete recovery")
    result = dict(route="host/udp", first_layer_ms=times, recovery_ms=int(recovery[0][1]),
                  reconnects=10, watch_denied=5)
    if idle:
        start = re.findall(r"idle-still-start (\d+) track \d+", viewer)
        finish = re.findall(r"idle-still-finish (\d+) max-probe-gap (\d+) timeouts (\d+)", viewer)
        first = re.findall(r"idle-still-first-ms ([\d.]+) ack-ms ([\d.]+)", viewer)
        require(start == [str(idle)] and len(finish) == len(first) == 1
                and int(finish[0][0]) >= idle * 1000 and finish[0][2] == "0",
                "missing idle interval or extra heartbeat timeouts")
        cold = re.search(r'compare "single" -4 layer ([\d.]+) ack ([\d.]+)', viewer)
        require(cold and tuple(map(float, first[0])) == tuple(map(float, cold.groups())),
            "cold response does not match the first operation")
        result.update(idle_ms=int(finish[0][0]), first_response_ms=float(first[0][0]),
                      first_ack_ms=float(first[0][1]))
    else:
        require("idle-still" not in viewer, "specify the idle interval")
    profiles = cuts(viewer, r"compare-profile ")
    require([p.splitlines()[0] for p in profiles] ==
            ['compare-profile "balanced"'] * 2 + ['compare-profile "smooth"'],
            "expected two balanced runs and one smooth run")
    rows, actions = [], []
    for profile in profiles:
        blocks = cuts(profile, r"compare-start ")
        require(len(blocks) == 4, "incomplete view series")
        for mode, block in zip(("single", "desktop", "multi", "desktop"), blocks):
            stats = compare_block(block, mode, samples, wheels)
            rows.append(dict(profile=profile.split('"')[1], **stats))
            if actions:
                actions.append("mode")
            actions.extend(["down", "up"] if mode == "desktop" else ["activate"])
            if idle and len(rows) == 1:
                actions.append("text")
            actions.extend(["text"] * (samples + 5) + ["wheel"] * wheels + ["text"])
    require(acks == [(action, True) for action in actions], "wrong input sequence")
    check_probe(probe, len(rows), samples, wheels, idle)
    result.update(groups=rows, samples=samples * len(rows), wheels=wheels * len(rows),
                  markers=actions.count("text"))
    return result


def continuity(mac, host, probe, seconds):
    """Reconcile a steady one-operation-at-a-time run, including refusals."""
    require(10 <= seconds <= 1800, "invalid duration")
    require("FAIL!" not in mac and mac.count("PASS   : ViewerTests::liveTrusted()") == 1
            and mac.count(" PAIR ") == 1 and mac.count("quick-complete 0") == 1
            and 'live-pair reverse false direct true days 7 route "host/udp"' in mac,
            "missing initial office pairing")
    viewers, pcs = cuts(mac, r'\bICE "'), cuts(host, r'(?m)^ICE ')
    require(len(viewers) == len(pcs) == 2, "expected initial pairing and one rejoin")
    for viewer, pc in zip(viewers, pcs):
        require(trial_routes(viewer, pc) == ["host/udp"], "unexpected route")
        require(re.findall(r"(?m)^grants=(\d+)\s*$", pc) == ["15"]
                and pc.count("consent=approved") == pc.count("peer=verified") ==
                pc.count("stop=viewer-quit") == 1, "unverified office session")
    require(not operations(viewers[0], pcs[0]), "input before rejoin")
    require('quick-session 1 "standard" watch false signed-beacon true route "host/udp"' in viewer
            and 'connected true displayed true' in viewer and
            'compare-start "single" "host/udp"' in viewer and "active 1 expected 1" in viewer,
            "not a single-window rejoin")
    start = re.findall(r"observe-start (\d+) utc (\d+) source (\d+) version (\d+)", viewer)
    end = re.findall(r"observe-end (\d+) utc (\d+) sent (\d+) completed (\d+) version (\d+) "
                     r"misses (\d+) recoveries (\d+) max-hold-ms (\d+) gap-ms (\d+)", viewer)
    require(len(start) == len(end) == 1, "missing continuity interval")
    duration, utc, source, version = map(int, start[0])
    elapsed, finish, total, done, last, lost, recovered, hold, gap = map(int, end[0])
    require(seconds == duration and 1000 * duration <= elapsed <= 1000 * duration + 28000
            and finish > utc and 0 < done <= total and 0 < version <= last and lost == recovered,
            "incomplete interval or recovery")
    marks = re.findall(r"observe-mark (\d+) at (\d+) op (\d+) accepted (true|false) "
                       r"ack (\d+) layer (-?\d+) version (\d+)", viewer)
    actions = operations(viewer, pc)
    numbers = re.findall(r"(?m)^op=(\d+) source=(\d+) geom=(\d+) action=(activate|text) "
                         r"ok=(\d+) target=\d+ epoch=(\d+)", pc)
    require(len(marks) == viewer.count("observe-mark") == total and
            len(numbers) == len(actions) == total + 1 and actions[0] == ("activate", True) and
            all(int(n[1]) == source and n[2] == numbers[0][2] and n[5] == numbers[0][5]
                for n in numbers), "wrong source, epoch, geometry or count")
    previous, prior_version, delays, acks = -1000, version, [], []
    for i, (index, at, op, allowed, ack, frame, gen) in enumerate(marks, 1):
        at, ack, frame, gen = map(int, (at, ack, frame, gen))
        accepted = allowed == "true"
        require(int(index) == i and op == numbers[i][0] and actions[i] == ("text", accepted)
                and previous + 1000 <= at < elapsed and prior_version <= gen <= last
                and at + max(ack, frame) <= elapsed and (frame >= 0 if accepted else frame == -1),
                "missing, repeated or unmatched input")
        if accepted:
            delays.append(frame)
            acks.append(ack)
        previous, prior_version = at, gen
    events = [x for x in probe.splitlines() if "marker=" in x or "wheel=" in x]
    ticks = re.findall(r"(?m)^window=A marker=L foreground=1 shift=0 tick=(\d+)\s*$", probe)
    require(len(delays) == len(events) == len(ticks) == done and
            list(map(int, ticks)) == sorted(map(int, ticks)) and
            probe.count("destroyed=A") == probe.count("destroyed=B") == 1,
            "unexpected, out-of-order or missing visible input")
    return dict(route="host/udp", duration_ms=elapsed, sent=total, completed=done,
                refused=total - done, misses=lost, recoveries=recovered,
                max_hold_ms=hold, max_gap_ms=gap, input_generation=[version, last],
                layer_p50_ms=percentile(delays, 50), layer_p95_ms=percentile(delays, 95),
                max_layer_ms=max(delays), max_ack_ms=max(acks))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs=3, metavar="LOG",
                        help="Mac log, Windows host log, Windows probe log")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--idle", type=int, default=0, choices=range(481), metavar="SECONDS")
    group.add_argument("--observe", type=int, choices=range(10, 1801), metavar="SECONDS")
    args = parser.parse_args()
    try:
        texts = (path.read_text(encoding="utf-8-sig", errors="replace") for path in args.logs)
        report = (continuity(*texts, args.observe) if args.observe
                  else verify(*texts, idle=args.idle))
        print(json.dumps(report, sort_keys=True))
    except (OSError, ValueError) as error:
        print("FAIL:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
