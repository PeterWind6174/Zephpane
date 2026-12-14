"""Validate Edge or Win32 fixture logs, then report per-window measurements."""
import argparse
import csv
import json
import math
import re
import statistics
from collections import Counter
from pathlib import Path

from check_trial import check, check_office_grant, require


def percentile(values, quantile):
    if not values:
        return None
    return round(sorted(values)[max(0, math.ceil(len(values) * quantile) - 1)], 2)


def stats(values):
    good = [v for v in values if isinstance(v, (float, int)) and v >= 0 and math.isfinite(v)]
    if not good:
        return None
    return dict(n=len(good), mean=round(statistics.mean(good), 2),
                p50=percentile(good, .5), p95=percentile(good, .95),
                peak=round(max(good), 2))


def check_continuity(samples, mac, host, sections):
    # An interrupted run can still have good averages and complete logs. A
    # control pause between statistics packets may be absent from all samples.
    require("viewer input waiting for link true" not in mac and
            not re.search(r"^input-version=.*\blink=1\b", host, re.M),
            "control paused during the run")
    require(samples and all(s.get("controlTimeouts") == 0 and
                            s.get("waitingForReply") is False for s in samples),
            "missing or interrupted heartbeat")
    for section in sections:
        for window in section["windows"][:3]:
            require(window["pausesOver500Ms"] == 0, "rolling window stalled")


def check_switch_commands(mac, host, ids, rounds):
    """For a clean switch run prove each activation on both operating systems."""
    check_office_grant(host)
    # ViewerTests cycles through the animated windows five times, then brings
    # each one forward in order before sampling its actual layer submissions.
    expected = []
    for count in (9, 3, 1):
        moving = ids[:min(count, 3)]
        expected.extend(moving[j % len(moving)] for j in range(5))
        expected.extend(moving)
    accepted, ignored = Counter(), Counter()
    activations = []
    current = None
    after_switch = False
    for line in host.splitlines():
        if not line.startswith("op="):
            continue
        row = re.fullmatch(r"op=(\d+) source=(\d+) geom=\d+ action=(\w+) ok=([01]) "
                           r"target=(\d+) epoch=(\d+)", line)
        require(row, "incomplete switch receipt")
        op, src, action, ok, target, epoch = row.groups()
        # The host logs its current epoch *after* applying a mode change.
        # Old visibility, heartbeat and report messages can trail that change.
        if action == "mode":
            require(src == target == "0" and (current is None or int(epoch) == current + 1),
                    "wrong mode target or generation")
            current = int(epoch)
        require(int(epoch) == current, "unexpected session generation")
        if action in ("visibility", "pulse", "report"):
            require(ok == "0" and after_switch, "unexpected background receipt")
            ignored[action] += 1
            continue
        require(ok == "1" and action in ("activate", "mode", "blur", "resize", "close"),
                "failed or unexpected window command")
        after_switch = action == "mode"
        accepted[action] += 1
        if action == "activate":
            require(src == target, "activation redirected to another window")
            activations.append((op, target))
    require(accepted["mode"] == 2 * rounds + 1 and
            [int(active) for _, active in activations] == expected, "wrong activation sequence")
    local = re.findall(r"\bconfirmed_activation op=(\d+) id=(\d+) key=1 active=1\b", mac)
    require(local == activations and mac.count("confirmed_activation ") == len(local),
            "missing or mismatched Mac activation")
    return dict(accepted=dict(accepted), rejected_after_switch=dict(ignored))


def check_sample_order(samples, result):
    counts = [n for n in (9, 3, 1) for _ in range(result[str(n)]["samples"])]
    require([s["count"] for s in samples] == counts, "unexpected sample phase")
    last = {}
    for sample in samples:
        n, elapsed = sample["count"], sample.get("elapsedMs")
        require(type(elapsed) is int and last.get(n, -1) < elapsed <= result[str(n)]["elapsed_ms"],
                "out-of-order or invalid sample timestamp")
        last[n] = elapsed


def summarize(mac, host, probe="", isolated=False, burst=False, continuous=False):
    case = "windowload" if "load-fixture" in mac or probe else "browserload"
    result = check(mac, host, probe, case)
    if burst:
        expected = 8 if burst is True else burst
        require(expected in (8, 50) and len(result.get("restart_ms", [])) == expected,
                "missing switch cycles")
        if expected == 50:
            require(result.get("fresh_tracks") == 500, "incomplete switch evidence")
    raw = [json.loads(line) for line in re.findall(r"load-sample (\{.+\})", mac)]
    for count in (9, 3, 1):
        section = result[str(count)]
        samples = [s for s in raw if s["count"] == count]
        if isolated:
            require(all(s["streams"] == count for s in samples),
                    "extra subscriptions in isolated measurement")
        ms = section["elapsed_ms"]
        for metric in ("controlMs", "hostCpu", "macCpu", "hostMB", "macMB", "mbps", "streams"):
            section[metric] = stats([s.get(metric) for s in samples])
        section["testMbps"] = stats([
            sum(max(0, r.get(key, -1)) for r in s["rows"]
                for key in ("bytesRate", "detailBytesRate")) * 8 / 1e6 for s in samples])
        section["series"] = [[s.get(k) for k in ("elapsedMs", "hostCpu", "macCpu", "hostMB",
                                                "macMB", "mbps", "controlMs")] for s in samples]
        cycles = re.findall(rf"load-cycle {count} \d \d+ (\d+) (\d+) (\d+)", mac)
        for i, name in enumerate(["activatedWithWaitMs", "resizeMs", "restoreMs"]):
            section[name] = stats([int(row[i]) for row in cycles])
        section["windows"] = []
        for i in range(count):
            rows = [next(r for r in s["rows"] if r["index"] == i) for s in samples]
            sizes = {(r["sourceW"], r["sourceH"]) for r in rows}
            require(len(sizes) == 1, "unstable sample geometry")
            item = {"size": list(sizes.pop()), "index": i,
                    "layerHz": round(section["frames"][i] * 1000 / ms, 2),
                    "avc": any(r.get("avc") for r in rows),
                    "exact": sum(1 for r in rows if r.get("fixed"))}
            for key in ("target", "interest", "capturedRate", "pushedRate", "encodedRate",
                        "sentRate", "receivedRate", "decodedRate", "shownRate", "rtt",
                        "decodeMs", "encodeMs", "bytesRate", "detailBytesRate"):
                item[key] = stats([r.get(key) for r in rows])
            if i < 3:
                match = re.findall(rf"load-layer {count} {i} (\[[\d,]*\])\r?$", mac, re.M)
                require(len(match) == 1, "missing or repeated layer acknowledgements")
                times = json.loads(match[0])
                require(len(times) == section["frames"][i] and len(times) >= 20 and
                        times == sorted(times) and 0 <= times[0] <= times[-1] <= ms,
                        "invalid layer timestamps")
                gaps = [b - a for a, b in zip([0] + times, times + [ms])]
                item["gapMs"] = stats(gaps)
                item["pausesOver500Ms"] = sum(1 for gap in gaps if gap > 500)
            section["windows"].append(item)
    if continuous:
        check_sample_order(raw, result)
        if case == "windowload" and result.get("fresh_tracks"):
            ids = [int(n) for n in re.findall(r"load-found \d (\d+) \d+ \d+", mac)]
            result["commands"] = check_switch_commands(mac, host, ids, len(result["restart_ms"]))
        check_continuity(raw, mac, host, (result[str(n)] for n in (9, 3, 1)))
        result["continuous"] = True
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mac", type=Path)
    parser.add_argument("host", type=Path)
    parser.add_argument("--probe", type=Path, help="required for window_load_probe")
    parser.add_argument("--isolated", action="store_true",
                        help="reject samples with other windows subscribed")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--burst", action="store_const", const=8,
                       help="require eight desktop/fusion round trips")
    modes.add_argument("--round-trips", dest="burst", type=int, choices=(8, 50),
                       help="require the specified number of round trips")
    parser.add_argument("--continuous", action="store_true",
                        help="require uninterrupted control and no rolling layer gap over 500 ms")
    parser.add_argument("--gpu", type=Path)
    args = parser.parse_args()
    result = summarize(*(p.read_text(encoding="utf-8-sig", errors="replace") if p else ""
                         for p in (args.mac, args.host, args.probe)), isolated=args.isolated,
                       burst=args.burst, continuous=args.continuous)
    if args.gpu:
        with args.gpu.open(encoding="ascii", newline="") as handle:
            readings = list(csv.DictReader(handle))
        result["windowsGpuEntireRun"] = {
            key: stats([float(r[key]) for r in readings]) for key in
            ("videoencode", "copy", "threeD", "totalMax")}
    print(json.dumps(result, sort_keys=True, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
