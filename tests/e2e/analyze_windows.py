"""Validate Edge or Win32 fixture logs, then report per-window measurements."""
import argparse
import csv
import json
import math
import re
import statistics
from pathlib import Path

from check_trial import check, require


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
