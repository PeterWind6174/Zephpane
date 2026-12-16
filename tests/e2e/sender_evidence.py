"""Match authenticated motion trials to their own outbound RTP statistics."""

import re


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sender_intervals(host, groups, wheels):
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
