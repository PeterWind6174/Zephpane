"""Cross-check the paced 1080p runs. Text summaries never include device keys."""

import argparse
import json
import math
import re
import sys
from pathlib import Path

from ice_evidence import valid_route

SAMPLES = {
    512: "df529354fadd4d57672bb298fc391f754c1e64c39bcac60ed4c0eec26f34bddd",
    768: "fa80fbb423516b8bc109e1f92d7c3529f01a4809289e8d414d3a2c86b277d03d",
    2048: "33199cc9fc6e1e80d1e4a2c382dfc7da873f81b860750eaeb6a6c65bee391e90",
}


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def rows(lines, prefix):
    result = []
    for line in lines:
        if not line.startswith(prefix):
            continue
        fields = [field.split("=", 1) for field in line.split() if "=" in field]
        require(len(fields) == len(dict(fields)), "duplicate field")
        result.append(dict(fields))
    return result


def one(lines, prefix):
    matches = rows(lines, prefix)
    require(len(matches) == 1, f"expected one record for {prefix}")
    return matches[0]


def latency(row):
    values = [float(row[f"p{q}_ms"]) for q in (50, 95, 99)]
    require(0 <= values[0] <= values[1] <= values[2] and math.isfinite(values[2]),
            "latency quantiles")
    return values


def quantiles(values):
    ordered = sorted(values)
    return [ordered[len(ordered) * q // 100] for q in (50, 95, 99)]


def timings(host, viewer, stats, hz, required):
    sent = rows(host.splitlines(), "point=")
    seen = rows(viewer.splitlines(), "point=")
    if not required and not sent and not seen:
        return  # Archived comparisons from before per-probe records.
    require(len(sent) == len(seen) == stats["decode"]["total"], "missing probe timing")
    previous = 0
    points = []
    for n, (a, b) in enumerate(zip(sent, seen), 1):
        require(a["point"] == "host" and b["point"] == "viewer" and
                int(a["id"]) == int(b["id"]) == n, "wrong probe timing")
        first, shown = int(a["frame"]), int(b["frame"])
        require(previous < first <= shown <= hz * 30, "probe frame order")
        previous = shown
        wait, submit = float(a["wait_ms"]), float(a["submit_ms"])
        echo, decode, extra = float(b["echo_ms"]), float(b["decode_ms"]), int(b["extra_ms"])
        require(0 <= wait <= decode <= 60000 and 0 <= echo <= 60000 and
                0 <= submit <= 60000 and 0 <= extra <= 5000 and
                b["interval"] in ("0", "1"), "probe duration or interval")
        points.append(dict(id=n, wait=wait, submit=submit, echo=echo, decode=decode,
                           extra=extra, frames=shown-first, measured=b["interval"] == "1"))
    subset = [p for p in points if p["measured"]]
    require(len(subset) == stats["decode"]["probes"] and
            subset[-1]["id"] - subset[0]["id"] + 1 == len(subset), "timing interval")
    for records, field in ((points, "all_ms"), (subset, "interval_ms")):
        for metric in ("echo", "decode"):
            samples = [p[metric] for p in records]
            require(quantiles(samples) == stats[metric][field], "probe summary mismatch")
    slow = max(subset, key=lambda p: p["decode"])
    stats["timing"] = dict(
        wait_ms=quantiles(p["wait"] for p in subset),
        submit_ms=quantiles(p["submit"] for p in subset),
        extra_ms=quantiles(p["extra"] for p in subset),
        later_frame=sum(p["frames"] > 0 for p in subset),
        slowest_in_interval={k: v for k, v in slow.items() if k != "measured"})


def strip_quality(viewer, host, frames, required):
    require(not rows(host.splitlines(), "quality="), "unexpected host quality")
    entries = rows(viewer.splitlines(), "quality=")
    if not required and not entries:
        return None
    require(len(entries) == 1 and entries[0]["quality"] == "strip", "strip quality")
    count, absolute, squared, over = (
        int(entries[0][k]) for k in ("pixels", "absolute", "squared", "over15"))
    require(count == frames * 24 * 64 and count > 0 and 0 <= over <= count,
            "strip coverage")
    channels = count * 3
    require(16 * over <= absolute <= 3 * (15 * (count - over) + 255 * over) and
            max(256 * over, absolute) <= squared <= 255 * absolute and
            absolute * absolute <= channels * squared, "inconsistent pixel errors")
    return dict(pixels=count, mae=absolute / channels, rmse=math.sqrt(squared / channels),
                over15=over / count)


def compare(viewer, host, mode, require_timing=False, require_quality=False):
    arguments = re.fullmatch(r"(vp8|avc)-paced(30|60)(?:-(upload|download)(?:-(512|2048))?)?", mode)
    require(arguments, "expected vp8-paced30, avc-paced60-upload, etc.")
    codec, hz, direction, preset = arguments.groups()
    limit = int(preset or 768)
    size = limit * 1024 * 16
    hz = int(hz)
    identities = {}
    stats = {"mode": mode}
    require("comparison failed" not in host + viewer, "comparison failed")
    for role, log in (("host", host.splitlines()), ("viewer", viewer.splitlines())):
        identity = identities[role] = one(log, "local=")
        require(re.fullmatch("[a-fA-F0-9]{64}", identity["local"]), "invalid key")
        routes = [row["ice"] for row in rows(log, "ice=")]
        require(routes and all(valid_route(r) for r in routes),
                "missing ICE route")
        result = one(log, "result ")
        pacing = one(log, "pacing ")
        require(result["side"] == role and int(result["hz"]) == hz and
                result["active"] == pacing["active"] == "1", "wrong test")
        if codec == "vp8":
            require(result["codec"] == "video/VP8" and result["impl"] == "libvpx",
                    "unexpected VP8 path")
        else:
            name = "MediaFoundation" if role == "host" else "VideoToolbox"
            require(result["codec"] == "video/H264" and result["impl"] == name and
                    result["hardware"] == "1", "unexpected H.264 path")
        frames = int(result["submitted_or_unique"])
        require(result["invalid"] == result["backwards"] == "0" and
                15 * hz <= frames <= 30 * hz and
                30 * hz - 12 <= int(result["last"]) <= 30 * hz and
                29 <= float(result["elapsed_s"]) <= 60, "invalid frame sequence")
        if role == "host":
            require(int(pacing["submitted"]) == frames and int(result["last"]) == 30 * hz,
                    "submitted count")
        stats[role] = dict(ice=routes, frames=frames, feedback=int(pacing["messages"]),
                           cpu=float(result["cpu_pct"]), peak_ms=float(result["longest_ms"]))
        if not direction:
            require(not rows(log, "copy="), "not a baseline")
            continue
        copy = one(log, "copy=")
        require(copy["copy"] == direction and copy["verified"] == "1" and
                int(copy["bytes"]) == size and int(copy["limit_kib_s"]) == limit,
                "file proof or direction")
        if role == "viewer":
            require(copy["sha256"] == SAMPLES[limit], "sample digest")
            require(3000 <= float(copy["begin_ms"]) <= 4000 and
                    18000 <= float(copy["end_ms"]) <= 31000, "transfer interval")
            first, last = int(copy["first"]), int(copy["last"])
            require(0 < first < last < size and last - first >= size // 2 and
                    int(copy["probes"]) <= 2 * int(copy["advanced"]) <= 2 * int(copy["probes"]),
                    "file progress")
            stats["copy"] = dict(probes=int(copy["probes"]), progress=last - first, size=size,
                                 duration_ms=float(copy["end_ms"]) - float(copy["begin_ms"]))
    a, b = identities["viewer"], identities["host"]
    require(a["local"] != b["local"] and a["local"] == b["accepted"] and
            b["local"] == a["accepted"], "different sessions")
    require(stats["host"]["frames"] >= stats["viewer"]["frames"], "extra frames")
    log = viewer.splitlines()
    require(len(rows(log, "response ")) == len(rows(log, "interval=")) == 2,
            "missing probe measurements")
    for kind in ("echo", "decode"):
        all_samples = one(log, "response kind=" + kind + " ")
        section = one(log, "interval=" + kind + " ")
        total, count = int(all_samples["issued"]), int(section["seen"])
        require(total == int(all_samples["seen"]) and 60 <= total <= 70 and
                all_samples["missed"] == all_samples["damaged"] == "0", "probe coverage")
        require(section["begin_ms"] == "4000" and section["end_ms"] == "18000" and
                30 <= count <= 36 and (not direction or count == stats["copy"]["probes"]),
                "probe window")
        stats[kind] = dict(total=total, all_ms=latency(all_samples),
                           probes=count, interval_ms=latency(section))
    for field in ("total", "probes"):
        require(stats["echo"][field] == stats["decode"][field], "sample count mismatch")
    timings(host, viewer, stats, hz, require_timing)
    quality = strip_quality(viewer, host, stats["viewer"]["frames"], require_quality)
    if quality:
        stats["quality"] = quality
    return stats


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", help="e.g. vp8-paced30-upload")
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", type=Path)
    parser.add_argument("--require-timing", action="store_true",
                        help="require both per-probe logs in addition to the summaries")
    parser.add_argument("--require-quality", action="store_true",
                        help="require pixel error totals for the decoded chart")
    args = parser.parse_args()
    try:
        print(json.dumps(compare(args.viewer.read_text(encoding="utf-8-sig"),
                                 args.host.read_text(encoding="utf-8-sig"), args.mode,
                                 require_timing=args.require_timing,
                                 require_quality=args.require_quality)))
    except (KeyError, ValueError, OSError) as exc:
        print("Invalid video comparison:", exc, file=sys.stderr)
        sys.exit(1)
