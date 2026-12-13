"""Cross-check the paced 1080p runs. Text summaries never include device keys."""

import argparse
import json
import math
import re
import sys
from pathlib import Path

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


def compare(viewer, host, mode):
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
        require(routes and all(re.fullmatch(r"[a-z0-9-]+/[a-z0-9-]+", r) for r in routes),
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
    return stats


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", help="e.g. vp8-paced30-upload")
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(compare(args.viewer.read_text(encoding="utf-8-sig"),
                                 args.host.read_text(encoding="utf-8-sig"), args.mode)))
    except (KeyError, ValueError, OSError) as exc:
        print("Invalid video comparison:", exc, file=sys.stderr)
        sys.exit(1)
