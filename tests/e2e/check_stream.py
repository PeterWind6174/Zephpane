"""Cross-check stream_session_test and still-image test logs without printing keys."""

import argparse
import json
import math
import re
import sys
from pathlib import Path

from ice_evidence import valid_route


LONG_PROFILES = {"soak": 360, "workday": 240, "trace30": 15}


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
    # Older two-machine logs predate the foreground and blocked-ACK checks.
    # Once either side claims them, both must report the entire experiment.
    priority = any(records(r, "priority") or records(r, "yield") for r in sides.values())
    for side, rows in sides.items():
        require(not any("channel error=" in row for row in rows), "channel error")
        if priority:
            require(one(rows, "priority") == dict(priority="3", pending="4", obsolete="2", commit="2")
                    and one(rows, "yield") == {"yield": "1", "clean_restart": "1"},
                    "incomplete foreground or confirmation checks")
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
    return dict(images=len(sizes), sent=total, decoded=sum(w * h * 4 for w, h in sizes),
                priority_exercised=priority)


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


def check_office(sides, mode, summary):
    hz = int(mode[6:])
    streams = [[6101], [6101, 6102, 6103], list(range(6101, 6110)),
               [6110] + list(range(6102, 6110))]
    for role, rows in sides.items():
        impl = "VideoToolbox" if role == "viewer" else "MediaFoundation"
        expected = {(i, t): ((1920, 1080, "video/H264", impl) if j == 0
                             else (960, 540, "video/VP8", "libvpx"))
                    for i, group in enumerate(streams) for j, t in enumerate(group)}
        for sample in records(rows, "verified"):
            pair = (int(sample["phase"]), int(sample["verified"]))
            require(int(sample["hz"]) == hz and expected.pop(pair, None) ==
                    (int(sample["width"]), int(sample["height"]), sample["codec"],
                     sample["impl"]), "unknown track or codec")
        require(not expected, "missing independent codec report")
    decoded = 0
    images = records(sides["viewer"], "first_image")
    initial = {}
    for phase, group in enumerate(streams):
        for track in group:
            initial.setdefault(track, phase)
    startup = {}
    for row in images:
        track = int(row["first_image"])
        require(initial.pop(track, None) == int(row["phase"]), "first image order")
        elapsed = float(row["since_open_ms"])
        delay = float(row["since_phase_ms"])
        require(0 <= delay <= elapsed and delay < 20000, "missing first image")
        startup[track] = elapsed if track == 6101 else delay
    require(not initial and not records(sides["host"], "first_image"),
            "incomplete first image records")
    ready = one(sides["viewer"], "first_command_ms")
    require(startup[6101] <= float(ready["first_command_ms"]) < 20000 and
            int(ready["pre_video_pulses"]) >= 0, "command before first image")
    heartbeats = sum(int(row["echo_n"]) for row in records(sides["host"], "phase"))
    require(int(summary["fresh"]) + int(ready["pre_video_pulses"]) == heartbeats and
            all(int(r["rejected"]) == 0 and int(r["pauses"]) == 0
                for side in sides.values() for r in records(side, "phase")),
            "missed command or interrupted office run")
    for i, row in enumerate(records(sides["viewer"], "phase")):
        count = 0
        for codec in ("avc", "vp8"):
            n = int(row.get(codec + "_n", 0))
            if i == 0 and codec == "vp8":
                require(n == 0, "unexpected single-window codec")
                continue
            samples = [float(row[codec + "_" + suffix]) for suffix in ("p50", "p95", "peak")]
            require(n > 0 and 0 < samples[0] <= samples[1] <= samples[2] < 90000,
                    "invalid per-codec responses")
            count += n
        require(count == int(row["decoded_n"]), "per-codec total mismatch")
        decoded += count
    require(decoded == int(summary["decoded"]) == int(summary["fresh"]) and
            not records(sides["viewer"], "pending"),
            "unmatched office command")
    return dict(hz=hz, first_ms=startup[6101], replacement_ms=startup[6110],
                first_command_ms=float(ready["first_command_ms"]))


def soak_counters(side, phases):
    """Verify counters in every interval of a long run."""
    require(side in ("viewer", "host") and phases, "missing soak intervals")
    total = markers = 0
    previous = {}
    for row in phases:
        windows, count = int(row["windows"]), int(row["count"])
        total += count
        require(windows > 0 and 2 <= int(row["min"]) <= count // windows and
                (windows != 1 or int(row["min"]) == count) and
                int(row["total"]) == total, "inconsistent phase frame counts")
        for field in ("seconds", "cpu_s", "stale", "accepted", "rejected",
                      "obsolete", "pauses"):
            parse = float if field in ("seconds", "cpu_s") else int
            value = parse(row[field])
            require(math.isfinite(value) and value >= previous.get(field, 0),
                    f"{side} invalid cumulative {field}")
            if field in ("accepted", "seconds"):
                require(value > previous.get(field, 0), f"no progress in {field}")
            previous[field] = value
        require(int(row["obsolete"]) <= int(row["rejected"]) and
                int(row["rss_kib"]) > 0, "invalid rejection or memory reading")
        for key in (("decoded", "gap") if side == "viewer" else ("echo",)):
            n = int(row[key + "_n"])
            times = [float(row[key + "_" + k]) for k in ("p50", "p95", "peak")]
            require(n > 0 and 0 <= times[0] <= times[1] <= times[2] and
                    math.isfinite(times[2]), f"invalid {key} distribution")
            if key == "gap":
                # Each source in the phase starts with no previous frame.
                require(n == count - windows, "incomplete per-track intervals")
            if key == "decoded":
                require(n <= count, "more matching markers than frames")
                markers += n
                require(markers <= previous["accepted"], "unconfirmed markers")
    return previous, markers


def check_soak_phases(side, phases, end):
    previous, markers = soak_counters(side, phases)
    require(int(end["decoded"]) == markers and
            0 <= int(end["after_recovery"]) <= markers and
            int(end["discarded"]) == previous["obsolete"] and
            int(end["fresh"]) == previous["accepted"], "inconsistent soak summary")


def marker_draws(host, *, decoded=None):
    """Account for the first draw of each accepted action before encoding."""
    fields = ("mark_drawn", "mark_replaced", "mark_waiting")
    if not any(k in row for row in host for k in fields):
        return {}  # Hosts from before the drawing counters were introduced.
    drawn = replaced = accepted = waiting = 0
    for row in host:
        require(all(k in row for k in fields), "incomplete marker drawing counters")
        d, r, w = (int(row[k]) for k in fields)
        n = int(row["accepted"])
        require(0 <= d - drawn <= int(row["count"]) and
                0 <= r - replaced <= n - accepted and w in (0, 1) and
                (n == accepted or d > drawn or w) and
                d + r + w == n, "invalid marker drawing counters")
        drawn, replaced, accepted, waiting = d, r, n, w
    result = dict(drawn=drawn, replaced_before_draw=replaced, waiting=waiting)
    # A frame and a phase notification can arrive in either order.
    # Only compare with the decoded count once both sides have finished.
    if decoded is not None:
        require(0 <= decoded <= drawn, "more markers decoded than drawn")
        result["drawn_without_match"] = drawn - decoded
    return {"marker_draws": result}


def marker_balance(viewer, host):
    """Only compare paired interval boundaries, even for staggered snapshots."""
    # Acknowledgements and the next phase notification share ordered control.
    # The image is independently paced. One marker may be seen in a later
    # phase or overwritten before capture. Neither implies a rejected action.
    common = min(len(viewer), len(host))
    require(common > 0, "no common intervals")
    decoded = peak = aligned = last_aligned = restored = 0
    for number, (local, remote) in enumerate(zip(viewer, host), 1):
        for field in ("accepted", "rejected", "obsolete"):
            require(int(local[field]) == int(remote[field]),
                    f"interval {number} mismatched {field} count")
        accepted = int(local["accepted"])
        decoded += int(local["decoded_n"])
        unmatched = accepted - decoded
        peak = max(peak, unmatched)
        if not unmatched:
            aligned += 1
            restored += number > last_aligned + 1
            last_aligned = number
    return dict(intervals=common, accepted=accepted, decoded=decoded,
                unmatched_at_boundary=unmatched, peak_unmatched=peak,
                aligned_boundaries=aligned, returns_to_zero=restored,
                intervals_since_alignment=common - last_aligned)


def marker_trace(sides):
    """Reconcile unique synthetic picture tags without comparing endpoint clocks."""
    events = {kind: {} for kind in ("send", "accept", "draw", "seen")}
    replaced, pending = [], None
    for side, lines in sides.items():
        host = side == "host"
        origin, response = ("accept", "draw") if host else ("send", "seen")
        first, second = events[origin], events[response]
        last_id = last_ms = boundary_ms = prior_matches = intervals = 0
        started = finished = held = False
        for line in lines:
            if line.startswith("trace="):
                require(not started and not finished and line == "trace=markers phases=15",
                        "wrong marker trace profile")
                started = True
            if line.startswith("done="):
                finished = True
            if line.startswith(side + "_hold="):
                # check_soak_holds has already verified paired transitions.
                # A picture may finish while held, but no new input may be
                # issued on the viewer or accepted by the host.
                require(started and not finished, "hold outside marker trace")
                held = line.startswith(side + "_hold=1 ")
                if not host:
                    stamp = int(dict(kv.split("=", 1) for kv in line.split())["elapsed_ms"])
                    require(stamp >= last_ms, "hold predates marker")
                    last_ms = stamp
            if not line.startswith(("mark=", "phase=")):
                continue
            require(started and not finished, "marker outside trace")
            if line.startswith("phase="):
                row = dict(kv.split("=", 1) for kv in line.split())
                intervals += 1
                boundary_ms = 1000 * float(row["seconds"])
                require(last_ms <= boundary_ms + 100, "marker after interval")
                if host:
                    require(len(first) == int(row["accepted"]) and
                            len(second) == int(row["mark_drawn"]) and
                            len(replaced) == int(row["mark_replaced"]) and
                            int(pending is not None) == int(row["mark_waiting"]),
                            "host marker trace mismatch")
                else:
                    require(len(second) - prior_matches == int(row["decoded_n"]),
                            "viewer marker trace mismatch")
                    prior_matches = len(second)
                continue
            match = re.fullmatch(r"mark=(\w+) id=(\d+) elapsed_ms=(\d+)", line)
            require(match and intervals < LONG_PROFILES["trace30"], "invalid marker row")
            event, tag, stamp = match.groups()
            tag, stamp = int(tag), int(stamp)
            require(0 < tag <= 65535 and stamp >= max(last_ms, boundary_ms - 100),
                    "invalid marker tag or clock")
            last_ms = stamp
            if event == origin:
                require(not held, "new marker command while paused")
                require(tag > last_id, "repeated or unordered marker")
                last_id = tag
                first[tag] = stamp
                if host:
                    if pending is not None:
                        replaced.append(pending)
                    pending = tag
            else:
                require(event == response and tag in first and tag not in second,
                        "orphan or repeated marker response")
                if host:
                    require(tag == pending, "drawing superseded marker")
                    pending = None
                second[tag] = stamp
        require(started and finished and intervals == LONG_PROFILES["trace30"],
                "incomplete marker trace")
    sent, accepted, drawn, seen = (events[k] for k in ("send", "accept", "draw", "seen"))
    end = records(sides["host"], "phase")[-1]
    require(accepted.keys() <= sent.keys() and seen.keys() <= drawn.keys() and
            len(sent) - len(accepted) == int(end["rejected"]) - int(end["obsolete"]),
            "unpaired marker trace")
    unmatched = sorted(drawn.keys() - seen.keys())
    return dict(sent=len(sent), accepted=len(accepted), drawn=len(drawn), seen=len(seen),
                replaced_count=len(replaced), unmatched_count=len(unmatched),
                first_replaced=replaced[:10], first_unmatched=unmatched[:10],
                waiting=pending, last_sent=max(sent, default=0))


def check_soak_holds(side, lines):
    """Even old --soak logs without a timer summary must prove recovery."""
    name = side + "_hold"
    active = False
    count = last_ms = last_token = phase_ms = 0
    finished = False
    for line in lines:
        if line.startswith("done="):
            finished = True
        if not line.startswith((name + "=", "phase=")):
            continue
        require(not finished, "event after session end")
        row = dict(field.split("=", 1) for field in line.split() if "=" in field)
        if line.startswith("phase="):
            phase_ms = 1000 * float(row["seconds"])
            # The stream fixture prints cumulative seconds to six significant digits.
            require(last_ms <= phase_ms + 100, "hold outside reported interval")
            continue
        require(row[name] == ("0" if active else "1") and int(row["utc_ms"]) > 0,
                f"{side} invalid hold event")
        if side == "viewer":
            stamp, token = int(row["elapsed_ms"]), int(row["remote_token"])
            require(stamp >= last_ms and stamp >= phase_ms - 100,
                    "hold time out of order")
            # observe() can detect a timeout with a probe in hand. Only a
            # fresh probe can release a hold. Do not compare the two UTC clocks.
            require(token >= 0 and (not active or token > last_token),
                    "missing fresh recovery probe")
            last_token = max(last_token, token)
            last_ms = stamp
        active = not active
        count += int(active)
    require(count and not active, f"{side} missing hold or recovery")
    require(last_ms <= phase_ms + 100, "hold after final interval")
    return count


def paired_logs(viewer, host):
    sides = {"host": host.splitlines(), "viewer": viewer.splitlines()}
    require("stream check failed" not in host + viewer, "fixture failed")
    identities = {side: one(rows, "local") for side, rows in sides.items()}
    a, b = (identities[side]["local"] for side in sides)
    require(all(re.fullmatch("[A-Fa-f0-9]{64}", k) for k in (a, b)), "invalid key")
    require(a != b and identities["host"]["accepted"] == b
            and identities["viewer"]["accepted"] == a, "different sessions")
    routes = [[r["ice"] for r in records(rows, "ice")] for rows in sides.values()]
    require(all(routes) and all(valid_route(route) for path in routes for route in path),
            "missing or invalid ICE route")
    return sides, dict(zip(sides, routes))


def interval_order(phases, period):
    for n, phase in enumerate(phases):
        require(int(phase["phase"]) == n and
                int(phase["windows"]) == (1, 3, 9)[min(n, 2)], "phase order")
        require(int(phase["min"]) > 0, "track received no frames")
        require(float(phase["seconds"]) + .1 >= period * (n + 1),
                "shorter than requested")


def progress(viewer, host, mode):
    """Describe partial observations only. Never substitutes for check()."""
    require(mode in LONG_PROFILES, "progress requires a long run")
    sides, routes = paired_logs(viewer, host)
    expected = LONG_PROFILES[mode]
    for lines in sides.values():
        profiles = records(lines, "trace")
        require(profiles == ([dict(trace="markers", phases="15")] if mode == "trace30" else []),
                "wrong marker trace profile")
    result = {"status": "incomplete", "mode": mode, "routes": routes,
              "planned_intervals": expected}
    history = {}
    for side, lines in sides.items():
        phases = history[side] = records(lines, "phase")
        require(0 < len(phases) <= expected, "invalid partial interval count")
        interval_order(phases, 120)
        counters, markers = soak_counters(side, phases)
        memory = [int(p["rss_kib"]) for p in phases]
        metric = "decoded" if side == "viewer" else "echo"
        result[side] = dict(intervals=len(phases), seconds=counters["seconds"],
                            frames=int(phases[-1]["total"]), rss_kib=memory[-1],
                            peak_rss_kib=max(memory), cpu_s=counters["cpu_s"],
                            discarded_frames=counters["stale"], accepted=counters["accepted"],
                            rejected=counters["rejected"], obsolete=counters["obsolete"],
                            metric=metric, worst_interval_p95_ms=max(
                                float(p[metric + "_p95"]) for p in phases))
        if side == "viewer":
            result[side]["decoded_markers"] = markers
        if len(memory) > 2:
            result[side]["rss_change_since_nine_kib"] = memory[-1] - memory[2]
    require(not all(records(rows, "done") for rows in sides.values()),
            "both endpoints stopped, run the complete check")
    result["markers"] = marker_balance(history["viewer"], history["host"])
    result["common_intervals"] = result["markers"]["intervals"]
    result.update(marker_draws(history["host"]))
    return result


def check(viewer, host, mode):
    sides, routes = paired_logs(viewer, host)
    result = {"mode": mode, "routes": routes}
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
    long_run = mode in LONG_PROFILES
    count, period = {"stall": (4, 2.4), "duplex": (3, 6), "matrix": (4, 20),
                     "matrix-fifo": (4, 20), "office30": (4, 20), "office60": (4, 20),
                     **{m: (n, 120) for m, n in LONG_PROFILES.items()}}[mode]
    endings = {}
    history = {}
    for side, rows in sides.items():
        end = endings[side] = one(rows, "done")
        phases = records(rows, "phase")
        require(end["side"] == side and end["done"] == "1" and
                int(end["phases"]) == len(phases) == count, "incomplete session")
        interval_order(phases, period)
        require(sum(int(row["count"]) for row in phases) == int(end["total"]),
                "missing or duplicate frames in totals")
        if long_run:
            check_soak_phases(side, phases, end)
            history[side] = phases
            result[side + "_holds"] = check_soak_holds(side, rows)
        result[side] = dict(frames=int(end["total"]), seconds=float(phases[-1]["seconds"]),
                            rejected=int(phases[-1]["rejected"]), stale=int(phases[-1]["stale"]))
    if long_run:
        result["markers"] = marker_balance(history["viewer"], history["host"])
    local = endings["viewer"]
    result.update(marker_draws(records(sides["host"], "phase"), decoded=int(local["decoded"])))
    if mode == "trace30":
        require("marker_draws" in result, "missing drawing counters")
        result["trace"] = marker_trace(sides)
    require(int(local["decoded"]) > 0 and int(local["fresh"]) > 0, "no confirmed changes")
    for field in ("discarded", "fresh"):
        require(local[field] == endings["host"][field], f"mismatched {field} count")
    if mode in ("matrix", "matrix-fifo", "office30", "office60"):
        require(int(local["discarded"]) == 0, "unexpected injected delay")
        if mode.startswith("office"):
            result.update(check_office(sides, mode, local))
            require(all(r.get("order") == "focus" for r in records(sides["host"], "phase")),
                    "office capture order")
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
    has_timing = bool(records(sides["viewer"], "timeouts"))
    if has_timing or long_run:
        require(holds == ["1", "0"] * (len(holds) // 2) + ["1"] * (len(holds) % 2),
                "input hold order")
        times = [int(row["elapsed_ms"]) for row in transitions]
        require(times == sorted(times) and all(t >= 0 for t in times), "local clock order")
        spans = [end - start for start, end in zip(times[::2], times[1::2])]
        result.update(hold_ms=spans)
        if has_timing:
            timing = one(sides["viewer"], "timeouts")
            require(int(timing["timeouts"]) == holds.count("1") and
                    int(timing["recovered"]) == holds.count("0"), "input hold counts")
            require(int(timing["longest_hold_ms"]) == max(spans, default=0) and
                    int(timing["last_hold_ms"]) == (spans[-1] if spans else 0) and
                    int(timing["heartbeat_gap_ms"]) >= 0, "input hold durations")
            result.update(heartbeat_gap_ms=int(timing["heartbeat_gap_ms"]))
    if mode == "duplex":
        require(len(holds) >= 4 and holds == ["1", "0"] * (len(holds) // 2),
                "missing viewer hold and recovery")
    result.update(fresh=int(local["fresh"]), decoded=int(local["decoded"]),
                  obsolete=int(local["discarded"]), viewer_holds=holds.count("1"))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["stall", "duplex", *LONG_PROFILES, "matrix", "matrix-fifo",
                                         "lose-host", "lose-viewer", "detail",
                                         "motion", "motion-avc", "office30", "office60"])
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", type=Path)
    parser.add_argument("--progress", action="store_true",
                        help="only inspect an incomplete long run, without a final marker trace")
    args = parser.parse_args()
    try:
        inspect = progress if args.progress else check
        print(json.dumps(inspect(args.viewer.read_text(encoding="utf-8-sig"),
                                 args.host.read_text(encoding="utf-8-sig"), args.mode)))
    except (KeyError, ValueError, OverflowError, OSError) as exc:
        print("Incomplete or invalid stream run:", exc, file=sys.stderr)
        sys.exit(1)
