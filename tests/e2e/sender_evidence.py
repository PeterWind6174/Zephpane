"""Match authenticated motion trials to their own outbound RTP statistics."""

import json
import math
import re


def require(ok, message):
    if not ok:
        raise ValueError(message)


def viewer_intervals(viewer, count):
    """Keep historical trials readable when they predate sender diagnostics."""
    if not viewer or not any(key in viewer for key in (
            '"packetSendMs"', '"encoderKbps"', '"shortSendPeakMs"', '"shortSendSamples"')):
        return [None] * count
    blocks = viewer.split("compare-start ")[1:]
    require(len(blocks) == count, "viewer and sender groups differ")
    rows = []
    for block in blocks:
        raw = re.findall(r'wheel-update \w+ \w+ \d+ (\{[^\r\n]+\})', block)
        require(raw and len(raw) == block.count("wheel-update "), "missing viewer diagnostics")
        rows.append([json.loads(record) for record in raw])
    return rows


def verify_viewer(track, points, reports):
    """Match reported pairs in order. Viewer samples need not cover every host tick."""
    def matches(prev, current, delay, target, stamp, count, peak):
        # reportAtMs is the existing Windows videoStats time echoed in a
        # fixture log. Never compare host uptime with the viewer's clock.
        if stamp is not None:
            if stamp != current["tick_ms"] or count != current.get("short_samples"):
                return False
            if peak is not None and abs(peak * 1000 - current["short_peak_us"]) > 0.500001:
                return False
        if prev is None:
            return (stamp is not None and delay is None and
                    (target is None or abs(target - current["target_kbps"]) <= 0.500001))
        packets = current["packets"] - prev["packets"]
        # Windows rounds the cumulative delay to the nearest microsecond
        # and the target to the nearest kilobit per second in its text log.
        delta = current["queue_us"] - prev["queue_us"]
        return ((delay is None or
                 (packets > 0 and abs(delay * packets * 1000 - delta) <= 1.0001)) and
                (target is None or abs(target - current["target_kbps"]) <= 0.500001))

    pairs = iter(zip([None] + points, points))
    means, targets, peaks = [], [], []
    short_samples = 0
    stamped = any("reportAtMs" in r for r in reports if isinstance(r, dict))
    for report in reports:
        require(type(report) is dict and type(report.get("track")) is int and
                report["track"] == int(track), "unexpected viewer publication")
        for field in ("packetSendMs", "encoderKbps"):
            if field in report:
                value = report[field]
                require(type(value) in (int, float) and
                        (0 <= value <= 60000 if field == "packetSendMs" else 0 < value <= 64000)
                        and math.isfinite(value), "invalid viewer sender measurement")
        delay, target = report.get("packetSendMs"), report.get("encoderKbps")
        stamp = report.get("reportAtMs")
        if stamped:
            require(type(stamp) is int and stamp > 0, "invalid sender report time")
        count, peak = report.get("shortSendSamples"), report.get("shortSendPeakMs")
        if "shortSendSamples" in report or "shortSendPeakMs" in report:
            require(stamped and type(count) is int and 1 <= count <= 8 and
                    type(peak) in (int, float) and 0 <= peak <= 60000,
                    "invalid short-window delay")
            peaks.append(peak)
            short_samples += count
        if delay is None and target is None and stamp is None:
            continue
        require(any(matches(prev, current, delay, target, stamp, count, peak)
                    for prev, current in pairs),
                "viewer measurement disagrees with sender")
        if delay is not None:
            means.append(delay)
        if target is not None:
            targets.append(target)
    require(means, "no comparable packet delay at viewer")
    out = dict(delay_samples=len(means), target_samples=len(targets),
               peak_interval_mean_ms=round(max(means), 3))
    if peaks:
        out.update(short_samples=short_samples, short_peak_ms=round(max(peaks), 3))
    return out


def sender_intervals(host, groups, wheels, viewer=None):
    """Match a wheel workload to its own publication, never to a background track.

    The outbound RTP delay is a lifetime total over packets, not frame latency.
    Retain the peak *interval mean* separately before and after the first wheel
    log entry. Stats are asynchronous, so neither is a per-event observation.
    """
    publications, samples, runs = {}, {}, {}
    for line in host.splitlines():
        if line.startswith("source="):
            source = re.match(r"source=([1-9]\d*) track=([1-9]\d*) geometry=([1-9]\d*)\b", line)
            require(source, "invalid source publication")
            publications[source[1]] = source[2], source[3]
        wheel = re.match(r"op=\d+ source=(\d+) geom=(\d+) action=wheel ok=1 target=(\d+)\b", line)
        if wheel:
            track, grid = publications.get(wheel[1], (None, None))
            require(track and grid == wheel[2] and wheel[1] == wheel[3],
                    "wheel has no matching publication")
            require(track not in runs or track == next(reversed(runs)),
                    "old publication reused for wheel group")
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
        if "short_samples=" in line or "short_peak_us=" in line:
            require(1 <= row.get("short_samples", 0) <= 8 and
                    0 <= row.get("short_peak_us", -1) <= 60000000,
                    "invalid short-window sender counter")
        row["wheels_seen"] = runs.get(key, 0)
        samples.setdefault(key, []).append(row)
    require(len(runs) == len(groups) and all(n == wheels for n in runs.values()),
            "wheel groups and publications differ")
    result = []
    for track, group, reports in zip(runs, groups, viewer_intervals(viewer, len(groups))):
        points = samples.get(track, [])
        require(len(points) >= 2 and all(
            p["packets"] > 0 and p["queue_us"] >= 0 and
            p["avc"] == int(group["codec"] == "H264") for p in points),
            "unavailable or mismatched sender statistics")
        before, after, following = [], [], []
        crossing = None
        for prev, current in zip(points, points[1:]):
            packets = current["packets"] - prev["packets"]
            delay = current["queue_us"] - prev["queue_us"]
            require(current["tick_ms"] > prev["tick_ms"] and packets >= 0 and
                    delay >= 0 and (packets or not delay), "sender counter reset")
            if packets:
                mean = round(delay / packets / 1000, 3)
                bucket = after if current["wheels_seen"] else before
                bucket.append(mean)
                # Use the host log order, never subtract timestamps across
                # machines. A straddling interval also contains earlier packets.
                if prev["wheels_seen"] == wheels:
                    following.append(mean)
                elif current["wheels_seen"] == wheels:
                    crossing = mean
        require(after, "no sender updates after wheel input")
        targets = [p["target_kbps"] for p in points if p["target_kbps"] > 0]
        result.append(dict(intervals=len(before) + len(after),
                           peak_interval_mean_before_ms=max(before, default=None),
                           peak_interval_mean_after_ms=max(after),
                           min_target_kbps=min(targets, default=None),
                           after_last=dict(reports=sum(p["wheels_seen"] == wheels for p in points),
                                           crossing_mean_ms=crossing, intervals=len(following),
                                           peak_mean_ms=max(following, default=None))))
        peaks = [p["short_peak_us"] for p in points if "short_peak_us" in p]
        if peaks:
            result[-1].update(short_samples=sum(p.get("short_samples", 0) for p in points),
                              short_peak_ms=max(peaks) / 1000)
        if reports is not None:
            result[-1]["viewer"] = verify_viewer(track, points, reports)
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
                if current["wheels_seen"]:
                    periods.append(delta)
            result[-1]["pipeline"] = {
                **{k: sum(p[k] for p in periods) for k in counters},
                "intervals": len(periods),
                "submitted_without_encode": sum(
                    p["pushed"] + p["repeated"] > 0 and not p["encoded"] for p in periods),
            }
    return result
