"""Cross-check stream_session_test and still-image test logs without printing keys."""

import argparse
import json
import re
import sys
from pathlib import Path


def require(ok, message):
    if not ok:
        raise ValueError(message)


def records(lines, name):
    return [
        dict(field.split("=", 1) for field in row.split() if "=" in field)
        for row in lines if row.startswith(name + "=")
    ]


def one(lines, name):
    rows = records(lines, name)
    require(len(rows) == 1, f"expected a single {name} record")
    return rows[0]


def check_detail(sides):
    sizes = [(939, 473), (1920, 1080), (3024, 1964), (5120, 2880)]
    for side, rows in sides.items():
        require(not any("channel error=" in row for row in rows), "channel error")
        require(one(rows, "pending") == {"pending": "49", "retained": "48"},
                "missing memory bound")
        require(one(rows, "interleaved") == dict(interleaved="11", windows="2",
                late_resume="1", retired="1", revoked="1"), "missing overlap tests")
        done = one(rows, "lossless")
        require(done["lossless"] == side and int(done["cases"]) == len(sizes) and
                0 < int(done["time-ms"]) <= 60000, "wrong side or incomplete run")
    host, viewer = sides["host"], sides["viewer"]
    require(one(host, "delayed_commit") == {"delayed_commit": "1", "verified": "2"},
            "missing delayed confirmation")
    require(not records(viewer, "delayed_commit") and not records(viewer, "detail")
            and not records(host, "exact"), "conflicting sides")
    sent = records(host, "detail")
    require([int(r["detail"]) for r in sent] == [1, 2, 3, 4] and
            [int(r["duplicate"]) for r in sent] == [2, 1, 1, 1] and
            all(int(r["sent"]) > 0 for r in sent), "missing sender confirmation")
    total = sum(int(r["sent"]) for r in sent)
    require(int(one(host, "lossless")["sent"]) == total and
            int(one(viewer, "lossless")["sent"]) == 0, "inconsistent byte total")
    require(records(viewer, "exact") ==
            [dict(exact=f"{w}x{h}", bytes=str(w * h * 4)) for w, h in sizes],
            "wrong pixel dimensions or content")
    return dict(images=len(sizes), sent=total, decoded=sum(w * h * 4 for w, h in sizes))


def check_motion(sides, avc):
    for side, rows in sides.items():
        require(not any("channel error=" in line or "motion failed" in line
                        for line in rows), "motion failed")
        codec = one(rows, "impl")
        expected = "MediaFoundation" if side == "host" else "VideoToolbox"
        require(codec["impl"] == (expected if avc else "libvpx") and
                (not avc or codec["hardware"] == "1"), "wrong codec")
        final = one(rows, "motion")
        require(final["motion"] == side and final["changes"] == "8",
                "missing transition")
    host, viewer = sides["host"], sides["viewer"]
    sent, seen = one(host, "motion"), one(viewer, "motion")
    require(sent["exact"] == seen["video"] == "8" and int(sent["repeats"]) >= 7,
            "missing video or still")
    changes = records(viewer, "change")
    require(len(changes) == 8 and not records(host, "change"), "motion records")
    blocked = 0
    regular, delayed, exact = [], [], []
    for i, row in enumerate(changes, 1):
        delay = 0 if i % 2 else 65
        require(int(row["change"]) == i and int(row["delay"]) == delay,
                "wrong transition order or delay")
        first, clean = float(row["first_ms"]), float(row["exact_ms"])
        require(delay < first < clean <= 45000 and 600 <= clean,
                "missing first frame or incorrect time")
        (delayed if delay else regular).append(first)
        exact.append(clean)
        refused = int(row["blocked"])
        require(refused >= 0, "blocked count")
        blocked += refused
    require(blocked == int(seen["blocked"]) and
            any(int(row["blocked"]) for row in changes[1::2]),
            "missing early frame or wrong total")
    return dict(regular_ms=regular, delayed_ms=delayed, still_ms=exact,
                blocked=blocked, repeats=int(sent["repeats"]))


def check(viewer, host, mode):
    sides = {"host": host.splitlines(), "viewer": viewer.splitlines()}
    require("stream check failed" not in host + viewer, "fixture failed")
    identities = {side: one(rows, "local") for side, rows in sides.items()}
    a, b = (identities[side]["local"] for side in sides)
    require(all(re.fullmatch("[A-Fa-f0-9]{64}", k) for k in (a, b)), "invalid key")
    require(a != b and identities["host"]["accepted"] == b
            and identities["viewer"]["accepted"] == a, "different sessions")
    routes = [[r["ice"] for r in records(rows, "ice")] for rows in sides.values()]
    require(all(routes) and all(re.fullmatch("[a-z0-9-]+/[a-z0-9-]+", route)
                                for path in routes for route in path), "missing ICE route")
    result = {"mode": mode, "routes": dict(zip(sides, routes))}
    if mode == "detail":
        result.update(check_detail(sides))
        return result
    if mode in ("motion", "motion-avc"):
        result.update(check_motion(sides, mode == "motion-avc"))
        return result
    if mode in ("lose-host", "lose-viewer"):
        terminating = mode[5:]
        for side, rows in sides.items():
            item = one(rows, "loss")
            require(item["side"] == side and not records(rows, "done"), "wrong side")
            if side == terminating:
                require(item["loss"] == "exit" and int(item["fresh"]) >= 10, "no exit")
            else:
                require(item["loss"] == "observed" and item["terminal"] == "1",
                        "missing terminal event")
                silent, delay = float(item["silent_ms"]), float(item["hold_ms"])
                require(0 <= delay <= silent < 55000, "invalid loss timing")
                require(silent <= 2750 or item["held"] == "1" and delay <= 2750,
                        "late input hold")
                result.update(observer=side, terminal_ms=silent,
                              hold_ms=delay if item["held"] == "1" else None)
        return result
    count, period = {"stall": (4, 2.4), "duplex": (3, 6), "matrix": (4, 20),
                     "matrix-fifo": (4, 20),
                     "soak": (360, 120)}[mode]
    endings = {}
    for side, rows in sides.items():
        end = endings[side] = one(rows, "done")
        phases = records(rows, "phase")
        require(end["side"] == side and end["done"] == "1" and
                int(end["phases"]) == len(phases) == count, "incomplete session")
        for n, phase in enumerate(phases):
            require(int(phase["phase"]) == n and
                    int(phase["windows"]) == (1, 3, 9)[min(n, 2)], "phase order")
            require(int(phase["min"]) > 0, "track received no frames")
            require(float(phase["seconds"]) + .1 >= period * (n + 1),
                    "shorter than requested")
        require(sum(int(row["count"]) for row in phases) == int(end["total"]),
                "missing or duplicate frames in totals")
        result[side] = dict(frames=int(end["total"]), seconds=float(phases[-1]["seconds"]),
                            rejected=int(phases[-1]["rejected"]), stale=int(phases[-1]["stale"]))
    local = endings["viewer"]
    require(int(local["decoded"]) > 0 and int(local["fresh"]) > 0, "no confirmed changes")
    for field in ("discarded", "fresh"):
        require(local[field] == endings["host"][field], f"mismatched {field} count")
    if mode in ("matrix", "matrix-fifo"):
        require(int(local["discarded"]) == 0, "unexpected injected delay")
        phases = records(sides["host"], "phase")
        if mode == "matrix-fifo" or any("order" in row for row in phases):
            order = "fifo" if mode == "matrix-fifo" else "focus"
            require(all(row.get("order") == order for row in phases),
                    "wrong capture order")
            together = 0
            for row in phases:
                count = int(row.get("queued_n", 0))
                require(count == int(row.get("submitted_n", 0)) and
                        0 <= count <= int(row["count"]), "invalid capture samples")
                if count:
                    require(int(row["windows"]) > 1, "unexpected contention")
                    for field in ("p50", "p95", "peak"):
                        require(0 <= float(row["queued_" + field]) <=
                                float(row["submitted_" + field]), "capture timing")
                    together += count
            require(together > 0, "no simultaneous deadlines")
            result.update(order=order, simultaneous=together)
    else:
        require(int(local["discarded"]) >= 2 and int(local["after_recovery"]) > 0,
                "recovery not demonstrated")
    transitions = records(sides["viewer"], "viewer_hold")
    holds = [r["viewer_hold"] for r in transitions]
    if records(sides["viewer"], "timeouts"):
        timing = one(sides["viewer"], "timeouts")
        require(holds == ["1", "0"] * (len(holds) // 2) + ["1"] * (len(holds) % 2),
                "input hold order")
        require(int(timing["timeouts"]) == holds.count("1") and
                int(timing["recovered"]) == holds.count("0"), "input hold counts")
        times = [int(row["elapsed_ms"]) for row in transitions]
        require(times == sorted(times), "local clock order")
        spans = [end - start for start, end in zip(times[::2], times[1::2])]
        require(int(timing["longest_hold_ms"]) == max(spans, default=0) and
                int(timing["last_hold_ms"]) == (spans[-1] if spans else 0),
                "input hold durations")
        result.update(hold_ms=spans, heartbeat_gap_ms=int(timing["heartbeat_gap_ms"]))
    if mode == "duplex":
        require(len(holds) >= 4 and holds == ["1", "0"] * (len(holds) // 2),
                "missing viewer hold and recovery")
    result.update(fresh=int(local["fresh"]), decoded=int(local["decoded"]),
                  obsolete=int(local["discarded"]), viewer_holds=holds.count("1"))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["stall", "duplex", "soak", "matrix", "matrix-fifo",
                                         "lose-host", "lose-viewer", "detail",
                                         "motion", "motion-avc"])
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(check(args.viewer.read_text(encoding="utf-8-sig"),
                               args.host.read_text(encoding="utf-8-sig"), args.mode)))
    except (KeyError, ValueError, OSError) as exc:
        print("Incomplete or invalid stream run:", exc, file=sys.stderr)
        sys.exit(1)
