"""Verify a liveTrusted LAN run from three private logs. Never print peer data."""

import argparse
import json
import math
from pathlib import Path
import re
import sys

from ice_evidence import trial_routes
from sender_evidence import sender_intervals

OBSERVE_SECONDS = range(10, 28801)
PASSIVE_SECONDS = range(10, 1801)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def cuts(text, start):
    positions = [m.start() for m in re.finditer(start, text)]
    return [text[a:b] for a, b in zip(positions, positions[1:] + [len(text)])]


def percentile(rows, p):
    return sorted(rows)[math.ceil(len(rows) * p / 100) - 1]


def operations(mac, host, *, snapshot=False):
    """Match op numbers, targets and acceptance. Op numbers restart per session."""
    names = "text|wheel|mode|down|up|activate|key"
    seen = re.findall(rf'op (\d+) "({names})" (true|false) source (\d+)', mac)
    sent = re.findall(rf'^op=(\d+) source=(\d+) geom=\d+ action=({names}) '
                      r'ok=(\d+) target=(\d+) epoch=(\d+)', host, re.M)
    require(len({op for op, *_ in sent}) == len(sent), "duplicate operation")
    replies = [(op, name, "true" if ok == "1" else "false", source)
               for op, source, name, ok, _, _ in sent]
    require(seen == (replies[:len(seen)] if snapshot else replies), "acknowledgement mismatch")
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
    startup = []
    trace_startup = "catalog_start=" in host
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
                startup.append(dict(mode=kind, watch=watch, open_ms=opened,
                                    first_layer_ms=layer, after_open_ms=layer - opened))
                if trace_startup:
                    catalog = re.search(r"(?m)^catalog_start=(\w+) required=([01]) "
                                        r"ready=([01]) elapsed_us=(\d+)\s*$", pc)
                    expected = ("fusion", "1") if kind == "standard" else ("desktop", "0")
                    require(catalog and catalog.groups()[:2] == expected,
                            "missing initial catalog trace or wrong startup mode")
                    ready = catalog[3] == "1"
                    require(ready or kind == "desktop", "fusion catalog not ready")
                    startup[-1].update(catalog_deferred=not ready, catalog_us=int(catalog[4]))
        acks = operations(viewer, pc)
        if i < 11:
            expected = [("text", False), ("mode", True)] if watch else []
            require(acks == expected, "missing view-only refusal or unexpected input")
    return startup, clients[-1], hosts[-1], acks


def startup_stats(rows):
    """Report paired delays. Subtracting two group medians would lose the pairing."""
    groups = {}
    for mode in ("desktop", "standard"):
        group = [row for row in rows if row["mode"] == mode]
        require(len(group) == 5, "expected five reconnects per mode")
        summary = dict(count=len(group), watch=sum(row["watch"] for row in group))
        fields = ["open_ms", "first_layer_ms", "after_open_ms"]
        if "catalog_us" in group[0]:
            fields.append("catalog_us")
            summary["catalog_deferred"] = sum(row["catalog_deferred"] for row in group)
        for field in fields:
            samples = [row[field] for row in group]
            summary[field] = dict(median=percentile(samples, 50), worst=max(samples))
        groups[mode] = summary
    return groups


def wheel_resolution(block, mode, wheels, canvas, motion):
    """Separate a decoded frame sent to the proxy from a visible native redraw."""
    receipts = re.findall(
        r'wheel-native "(\w+)" (\d+) pixels (\d+) (\d+) sent ([\d.]+) '
        r'dispatch ([\d.]+) layer ([\d.]+)[ \t]*\r?$', block, re.M)
    summaries = re.findall(
        r'wheel-resolution "(\w+)" reduced (\d+) native-after-last-ms ([\d.]+)'
        r'(?: native-layer-ms ([\d.]+))?[ \t]*\r?$', block, re.M)
    require(len(summaries) == block.count("wheel-resolution ") <= 1 and
            len(receipts) == block.count("wheel-native ") <= 1, "invalid resolution records")
    sizes = [(int(w), int(h)) for *_, w, h in motion if w and h]
    if not sizes and not receipts and not (summaries and summaries[0][-1]):
        # Historical runs measured only dispatch. Do not infer a layer receipt.
        if not summaries:
            return {}
        name, reduced, dispatch, _ = summaries[0]
        require(name == mode, "wrong resolution workload")
        return dict(reduced_dispatches=int(reduced), native_dispatch_ms=float(dispatch))
    require(summaries and receipts and len(sizes) == len(motion) and
            all(640 <= w <= canvas[0] and 360 <= h <= canvas[1] for w, h in sizes),
            "incomplete visible resolution evidence")
    name, serial, w, h, sent, dispatch, shown = receipts[0]
    title, reduced, submitted, restored = summaries[0]
    require(name == title == mode and int(serial) == wheels and restored and
            (int(w), int(h)) == canvas, "wrong native marker or dimensions")
    sent, dispatch, shown = map(float, (sent, dispatch, shown))
    last_sent, last_seen = map(float, motion[-1][3:5])
    require(sent == last_sent and sent <= dispatch <= shown and shown >= last_seen and
            (shown == last_seen if sizes[-1] == canvas else shown > last_seen) and
            abs((dispatch - sent) - float(submitted)) < 0.025 and
            abs((shown - sent) - float(restored)) < 0.025, "inconsistent native timing")
    previews = sum(pair != canvas for pair in sizes)
    require(previews <= int(reduced), "missing preview dispatches")
    return dict(reduced_dispatches=int(reduced), reduced_updates=previews,
                native_dispatch_ms=float(submitted), native_restore_ms=float(restored),
                native_after_visible_ms=round(shown - last_seen, 3),
                motion_sizes=sorted(set(sizes)))


def wheel_timeline(block, mode, wheels, motion):
    """Count every input up to the first layer showing that position or later."""
    if "wheel-timeline" not in block:
        return {}  # Earlier fixtures did not retain coalesced inputs' send times.
    chunks = re.findall(r"wheel-timeline (\w+) (\d+) ([0-9/,]+)[ \t]*\r?$", block, re.M)
    require(len(chunks) == block.count("wheel-timeline") == (wheels + 29) // 30,
            "incomplete scroll timeline")
    sent, received, dispatches = [], [], []
    for label, first, data in chunks:
        entries = data.split(",")
        require(label == mode and int(first) == len(sent) + 1 and
                len(entries) == min(30, wheels - len(sent)), "wrong scroll chunk")
        for pair in entries:
            require(re.fullmatch(r"\d{1,12}/\d{1,12}/\d{1,12}", pair), "invalid timing tuple")
            start, ack, dispatch = map(int, pair.split("/"))
            require(0 <= start <= ack and (not sent or start > sent[-1]) and
                    (not received or ack >= received[-1]), "misordered scroll timeline")
            sent.append(start)
            received.append(ack)
            dispatches.append(dispatch)
    rates = re.findall(r'wheel-summary "\w+" events \d+ hz ([\d.]+) ', block)
    require(len(rates) == 1 and len(sent) == wheels > 1 and
            abs((wheels - 1) * 1e9 / (sent[-1] - sent[0]) - float(rates[0])) < .01,
            "inconsistent scroll input rate")
    waits, before_layer, display = [], [], []
    require(len(motion) == sum(n > 0 for n in dispatches), "unexpected scroll dispatches")
    for _, n, _, start, layer, *_ in motion:
        stop = int(n)
        staged = dispatches[stop - 1]
        require(abs(sent[stop - 1] / 1e6 - float(start)) < .00001,
                "scroll timestamp does not match visible marker")
        require(staged > 0 and sent[stop - 1] <= staged and
                staged / 1e6 <= float(layer) + .00001, "invalid scroll dispatch")
        display.append(max(0., float(layer) - staged / 1e6))
        before_layer.extend((staged - stamp) / 1e6 for stamp in sent[len(waits):stop])
        waits.extend(float(layer) - stamp / 1e6 for stamp in sent[len(waits):stop])
    require(len(waits) == wheels and min(waits) >= 0, "missing visible scroll progress")
    acks = [(b - a) / 1e6 for a, b in zip(sent, received)]
    # The last event always has its own visible marker. Compute all stages
    # from the same event and the viewer clock. ACK and video are independent.
    waits_ns = [round(t * 1e6) for t in waits]
    last = dict(visible_ms=waits_ns[-1] / 1e6, ack_ms=acks[-1],
                dispatch_ms=before_layer[-1],
                dispatch_minus_ack_ms=(dispatches[-1] - received[-1]) / 1e6,
                after_dispatch_ms=round(display[-1], 6))
    return {"wheel_inputs": dict(events=wheels, unique_layers=len(motion),
                                 slowest_input=waits_ns.index(max(waits_ns)) + 1,
                                 slowest_ns=max(waits_ns), stop=last,
                                 over_100_ms=sum(t > 100_000_000 for t in waits_ns),
                                 at_least_1s=sum(t >= 1_000_000_000 for t in waits_ns),
                                 first_ms=round(waits[0], 3),
                                 p50_ms=round(percentile(waits, 50), 3),
                                 p95_ms=round(percentile(waits, 95), 3),
                                 max_ms=round(max(waits), 3),
                                 over_200_ms=sum(delay > 200 for delay in waits),
                                 dispatch_p95_ms=round(percentile(before_layer, 95), 3),
                                 layer_after_dispatch_p95_ms=round(percentile(display, 95), 3),
                                 ack_p95_ms=round(percentile(acks, 95), 3),
                                 max_ack_ms=round(max(acks), 3))}


def scroll_summary(rows, *, lan):
    """Describe one verified motion series, without treating it as a release gate."""
    if not rows or not any("wheel_inputs" in row for row in rows):
        return {}
    require(all("wheel_inputs" in row for row in rows), "incomplete scroll timelines")
    groups = [row["wheel_inputs"] for row in rows]
    worst = max(range(len(groups)), key=lambda i: groups[i]["slowest_ns"])
    stops = [group["stop"]["visible_ms"] for group in groups]
    metrics = dict(segments=len(groups), events=sum(group["events"] for group in groups),
                   over_200_ms=sum(group["over_200_ms"] for group in groups),
                   at_least_1s=sum(group["at_least_1s"] for group in groups),
                   slowest_segment=worst + 1, slowest_input=groups[worst]["slowest_input"],
                   slowest_ms=groups[worst]["slowest_ns"] / 1e6,
                   slowest_stop_segment=stops.index(max(stops)) + 1,
                   stop_p95_ms=percentile(stops, 95), stop_max_ms=max(stops))
    # A preview covering the last wheel tick is not proof of native redraw.
    if all("native_restore_ms" in row for row in rows):
        metrics["native_stop_p95_ms"] = round(percentile(
            [row["native_restore_ms"] for row in rows], 95), 3)
    if all("native_after_visible_ms" in row for row in rows):
        redraw = [row["native_after_visible_ms"] for row in rows]
        metrics["native_after_visible_max_ms"] = max(redraw)
        if max(redraw):
            metrics["slowest_redraw_segment"] = redraw.index(max(redraw)) + 1
    if lan:
        # Nearest-rank P95, tested before rounding. The 100 ms target only
        # applies to the designated LAN workload, never to the relay sample.
        metrics["lan_segments_within_100_ms"] = sum(
            g["over_100_ms"] * 20 <= g["events"] for g in groups)
    return {"scroll_summary": metrics}


def wheel_quality(block, mode, unreadable, visible, repeats):
    if "wheel-quality" not in block:
        return {}  # Recordings before the diagnostic counters.
    report = re.search(r'(?<!\S)wheel-quality "(\w+)" invalid (\d+) mixed (\d+) inverse (\d+) '
                       r'prefix (\d+) other (\d+) nearby (\d+) longest (\d+)[ \t]*\r?$',
                       block, re.M)
    require(report and block.count("wheel-quality") == block.count("wheel-summary") == 1 and
            report[1] == mode and
            max(block.rfind("wheel-layer "), block.rfind("wheel-timeline ")) < report.start()
            < block.index("wheel-summary ") and
            block[report.end():block.index("wheel-summary ")].count("\n") == 1,
            "unexpected scroll quality record")
    counts = list(map(int, report.groups()[1:]))
    missing, mixed, inverse, prefix, other, nearby, longest = counts
    require(sum(counts[:5]) == unreadable and nearby <= mixed + inverse + prefix and
            0 <= longest <= unreadable <= longest * (visible + repeats + 1),
            "inconsistent unreadable scroll markers")
    return dict(marker_quality=dict(invalid=missing, mixed=mixed, inverse=inverse,
                                    prefix=prefix, other=other, nearby=nearby, longest=longest))


def compare_block(block, mode, count, wheels, route="host/udp", codec="H264"):
    header = block.splitlines()[0]
    if " profile " in header:
        require("wheel-timeline " in block, "missing scroll input timeline")
    active = 2 if mode == "multi" else 1
    require(route in ("host/udp", "relay/udp", "relay/tcp") and
            header.startswith(f'compare-start "{mode}" "{route}" ')
            and f"active {active} expected {active} " in header, "wrong workload")
    size = re.search(r'canvas (\d+) (\d+) rtp QVariant\(\w+, (\d+)\) '
                     r'QVariant\(\w+, (\d+)\)', header)
    require(size and size.groups()[:2] == size.groups()[2:] and int(size[1]) > 1000
            and int(size[2]) > 0, "unmatched display and stream dimensions")
    encoders = {"H264": ("MediaFoundation", "VideoToolbox"), "VP8": ("libvpx", "libvpx")}
    require(codec in encoders and f'"video/{codec}"' in header and
            all(header.count(f'"{value}"') == encoders[codec].count(value)
                for value in encoders[codec]), "codec mismatch")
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
                        r'layer ([\d.]+)(?: pixels (\d+) (\d+))?[ \t]*\r?$', block, re.M)
    require(len(motion) == block.count("wheel-layer "), "malformed wheel sample")
    serial, shown, delays = 0, [], []
    for name, n, delay, sent, layer, *_ in motion:
        require(name == mode and serial < int(n) <= wheels, "stale wheel sequence")
        require(0 <= float(sent) < float(layer) and 0 < float(delay)
                and abs(float(layer) - float(sent) - float(delay)) < 0.025
                and (not shown or float(layer) > shown[-1]), "invalid frame timing")
        serial = int(n)
        shown.append(float(layer))
        delays.append(float(delay))
    require(serial == wheels and len(shown) > 1, "incomplete wheel motion")
    steps = re.findall(r'wheel-step "(\w+)" interval-ms (\d+)[ \t]*\r?$', block, re.M)
    require(len(steps) == block.count("wheel-step ") <= 1, "invalid step metadata")
    if steps:
        name, period = steps[0]
        sent_at = [float(event[3]) for event in motion]
        require(name == mode and 500 <= int(period) <= 2000 and
                len(motion) == wheels == 30 and
                all(b - a >= int(period) - 2 for a, b in zip(sent_at, sent_at[1:])),
                "incomplete or bunched single-step wheel test")
    stats = re.findall(r'wheel-summary "(\w+)" events (\d+) hz [\d.]+ frames (\d+) '
                       r'fps ([\d.]+) unreadable (\d+) repeated (\d+) p50 ([\d.]+) '
                       r'p95 ([\d.]+) max ([\d.]+)', block)
    fps = 1000 * (len(shown) - 1) / (shown[-1] - shown[0])
    require(len(stats) == 1 and stats[0][:3] == (mode, str(wheels), str(len(shown)))
            and abs(float(stats[0][3]) - fps) < 0.02
            and list(map(float, stats[0][6:])) ==
            [percentile(delays, 50), percentile(delays, 95), max(delays)],
            "inconsistent motion statistics")
    gaps = [b - a for a, b in zip(shown, shown[1:])]
    canvas = (int(size[1]), int(size[2]))
    resolution = wheel_resolution(block, mode, wheels, canvas, motion)
    resolution.update(wheel_timeline(block, mode, wheels, motion))
    if ("wheel_inputs" in resolution and "native_restore_ms" in resolution and
            tuple(map(int, motion[-1][-2:])) == canvas):
        last = resolution["wheel_inputs"]["stop"]
        require(abs(last["dispatch_ms"] - resolution["native_dispatch_ms"]) < .001,
                "native dispatch mismatch for the same visible marker")
    resolution.update(wheel_quality(block, mode, int(stats[0][4]), len(shown), int(stats[0][5])))
    if steps:
        require(resolution.get("reduced_dispatches") == 0 and
                resolution.get("reduced_updates") == 0, "single step lost native resolution")
        resolution["step_ms"] = int(steps[0][1])
    return dict(mode=mode, width=int(size[1]), height=int(size[2]), p50=p50, p95=p95,
                unreadable=int(stats[0][4]), repeated=int(stats[0][5]), **resolution,
                p99=percentile(layers, 99), max_ms=max(layers), frames=len(shown),
                fps=round(fps, 2), max_gap_ms=round(max(gaps), 2),
                gaps_over_100_ms=sum(gap > 100 for gap in gaps),
                wheel_p50=percentile(delays, 50), wheel_p95=percentile(delays, 95),
                wheel_p99=percentile(delays, 99), wheel_max_ms=max(delays))


def check_probe(probe, groups, samples, wheels, idle, rendered, before=0, after=0):
    wanted = ["L"] * before + (["S"] if idle else [])
    for _ in range(groups):
        wanted += ["L"] * (samples + 4) + ["W"] + list(range(1, wheels + 1)) + ["V"]
    wanted.extend(["L"] * after)
    events, ticks = [], []
    require("unexpected-wheel" not in probe, "unexpected wheel target, direction or overflow")
    notifications = 0
    presented = []
    for line in probe.splitlines():
        if "marker=" in line:
            marker = re.fullmatch(r"window=A marker=([LSWV]) foreground=1 shift=0 tick=(\d+)", line)
            require(marker, "wrong window or marker")
            events.append(marker[1])
            ticks.append(int(marker[2]))
            if marker[1] == "W":
                presented.append(set())
        elif "wheel=" in line:
            # Windows may combine detents into one WM_MOUSEWHEEL. The
            # foreground probe increments its serial by the displacement.
            wheel = re.fullmatch(r"wheel=(\d+) delta=-(\d+) tick=(\d+)", line)
            require(wheel and presented, "unexpected wheel displacement")
            serial, delta, tick = map(int, wheel.groups())
            count, remainder = divmod(delta, 120)
            require(not remainder and 1 <= count <= serial <= wheels,
                    "fractional, empty or overflowing wheel displacement")
            events.extend(range(serial - count + 1, serial + 1))
            ticks.append(tick)
            presented[-1].add(serial)
            notifications += 1
    require(events == wanted and ticks == sorted(ticks), "wrong probe sequence")
    require(len(rendered) == len(presented) == groups and
            all(seen <= sent for seen, sent in zip(rendered, presented)),
            "reported wheel frame never painted on Windows")
    require(probe.count("destroyed=A") == probe.count("destroyed=B") == 1, "probe not closed")
    if idle:
        require(ticks[1] - ticks[0] >= idle * 1000 - 50, "short Windows idle interval")
    return notifications


def single_body(mac, host, *, progress=False, passive=False):
    """Verify the bounds and identity of one unremembered LAN session."""
    require(mac.count(" PAIR ") == mac.count("lan-single-use approved") == 1 and
            mac.count("lan-single-use closed") == mac.count("PASS   : ViewerTests::liveTrusted()") ==
            mac.count("Totals: 3 passed, 0 failed, 0 skipped") == int(not progress)
            and "FAIL!" not in mac and "quick-" not in mac and "live-pair " not in mac
            and "heartbeat-recovery" not in mac and (passive or "waiting for link true" not in mac),
            "incomplete single-use session")
    grants = ["consent=pending", "peer=verified", "grants=15", "consent=approved"]
    if not progress:
        grants.append("stop=viewer-quit")
    require(trial_routes(mac, host) == ["host/udp"] and
            re.findall(r"^(?:consent|peer|grants|stop)=\S+", host, re.M) ==
            grants and (passive or not re.search(r"^input-version=.* paused=1", host, re.M)),
            "unexpected single-use route, grant or interruption")
    before, workload = mac.split("lan-single-use approved")
    body, closed, after = workload.partition("lan-single-use closed")
    require(" PAIR " in before and
            (progress or (closed and "PASS   : ViewerTests::liveTrusted()" in after)) and
            not re.search(r'\bop \d+ "|compare-start|observe-|passive-|post-gap|gap-key-check',
                          before + after) and
            not re.search(r"^(?:op|source)=", host.split("consent=approved")[0], re.M) and
            not re.search(r"^(?:op|source)=", host.partition("stop=viewer-quit")[2], re.M),
            "activity outside single-use session")
    return body


def check_post_gap(body, host, source, track, *, keys=False):
    """No automatic retry. Check the separate probe after the idle observation."""
    summary = re.findall(r"post-gap (\d+) blocked (\d+) selected (\d+) feedback (\d+) "
                         r"layer-ms (\d+) version 3 paint ([01]) ([01])$", body, re.M)
    require(len(summary) == body.count("post-gap") == 1, "missing new selection and feedback")
    target, denied, select, mark, delay, old, new = map(int, summary[0])
    require(source == target and 0 < denied < select < mark and 0 <= delay <= 9000 and old != new,
            "wrong post-gap target, order or feedback")
    _, _, after = body.partition("passive-end ")
    refused = [(denied, "wheel")]
    result = dict(blocked=denied, selected=select, feedback=mark, layer_ms=delay)
    if keys:
        check = re.findall(r"gap-key-check (\d+) text (\d+) shift-down (\d+) shift-up (\d+)$",
                           after, re.M)
        require(len(check) == body.count("gap-key-check") == 1, "missing keyboard refusal summary")
        window, text, down, up = map(int, check[0])
        require(window == source and denied < text < down < up < select,
                "incorrect keyboard target or sequence")
        refused.extend([(text, "text"), (down, "key"), (up, "key")])
        result.update(blocked_text=text, blocked_shift_down=down, blocked_shift_up=up)
    n = re.findall(r'\bop (\d+) "', after)
    require(n == [str(op) for op, _ in refused] + [str(select), str(mark)] and
            after.index(f'op {mark} "') < after.index("post-gap") and
            all(re.search(rf'op {op} "{kind}" false source {source} target 0 '
                          r'gesture 0 reason "select-after-return"$', after, re.M)
                for op, kind in refused) and
            re.search(rf'op {select} "activate" true source {source} target {source}\b', after),
            "unsolicited operation or missing refusal")
    if keys:
        require(after.index(f'op {up} "') < after.index("gap-key-check") <
                after.index(f'op {select} "'), "keyboard results outside the refusal interval")
    rows = re.findall(r"^op=(\d+) source=(\d+) geom=(\d+) action=\w+ ok=\d+ target=\d+ "
                      r"epoch=(\d+)(.*)$", host, re.M)
    require(len(rows) == len(refused) + 3 and int(rows[0][0]) < denied and
            len({r[1:4] for r in rows}) == 1 and int(rows[0][1]) == source and
            int(rows[0][3]) > 0 and
            all(row[4] == " reason=select-after-return" for row in rows[1:-2]) and
            all(not rows[i][4] for i in (0, -2, -1)) and
            re.search(rf"^source={source} track={track} geometry={rows[0][2]}\b", host, re.M) and
            host.index("input-version=3 ") < host.index(f"op={denied} ") <
            host.index(f"op={mark} ") < host.index("release=viewer-quit "),
            "changed source, geometry or session after the gap")
    return result


def passive_session(mac, host, probe, seconds, *, require_gap=False, after_gap=False,
                    after_gap_keys=False):
    """Only initial selection is allowed during the idle observation."""
    body = single_body(mac, host, passive=True)
    require((not after_gap and "post-gap" not in body) or (after_gap and require_gap),
            "post-gap operations require a separate interruption test")
    require((not after_gap_keys and "gap-key-check" not in body) or (after_gap_keys and after_gap),
            "keyboard refusals require a post-gap test")
    require(seconds in PASSIVE_SECONDS and body.count("compare-start ") == 1 and
            re.search(r'compare-start "single" "host/udp"[^\n]* active 1 expected 1\b', body) and
            not re.search(r"observe-|wheel-|heartbeat-recovery", body),
            "expected one passive primary window")
    start = re.findall(r"passive-start (\d+) source (\d+) track (\d+) version 1 "
                       r"shown (\d+) utc (\d+)$", body, re.M)
    end = re.findall(r"passive-end (\d+) source (\d+) version (\d+) shown (\d+) "
                     r"holds (\d+) recoveries (\d+) last-ms (\d+) gap-ms (\d+) "
                     r"click-required (true|false)$", body, re.M)
    require(len(start) == len(end) == 1, "missing start or end of passive trial")
    planned, source, track, shown, utc = map(int, start[0])
    elapsed, target, version, final, holds, recovered, last, gap = map(int, end[0][:-1])
    require(planned == seconds and 1000 * seconds <= elapsed <= 1000 * seconds + 2000 and
            source == target > 0 and track > 0 and final > shown > 0 and utc > 0 and
            holds == recovered and holds in (0, 1) and version == 1 + 2 * holds and
            0 < gap <= elapsed + 2000 and
            end[0][-1] == str(bool(holds)).lower(), "unexpected duration, target or recovery")
    initial = body.split("passive-start")[0]
    actions = [("activate", True)]
    if after_gap:
        actions.append(("wheel", False))
        if after_gap_keys:
            actions += [("text", False), ("key", False), ("key", False)]
        actions += [("activate", True), ("text", True)]
    require(len(re.findall(r"\bop \d+ ", body)) == len(re.findall(r"^op=", host, re.M)) ==
            len(actions) and operations(body, host) == actions and
            re.search(rf'op \d+ "activate" true source {source} target {source}\b', initial) and
            initial.index('"activate"') < body.index("compare-start ") < len(initial) and
            re.search(rf"^source={source} track={track} geometry=\d+", host, re.M) and
            re.findall(r"^catalog_start=(\S+)", host, re.M) == ["fusion"],
            "expected only the initial activation of the recorded source")
    events = re.findall(r"^(?:down|up|window|modifier|wheel|shift-state|destroyed)=.*$", probe, re.M)
    if after_gap:
        require(len(events) == 4 and
                re.fullmatch(r"window=A marker=L foreground=1 shift=0 tick=\d+", events[1]),
                "expected one foreground feedback marker and no wheel")
        del events[1]
    require("unexpected-wheel" not in probe and
            events == ["shift-state=0", "destroyed=A", "destroyed=B"] and
            re.findall(r"^opened=([AB]) ", probe, re.M).count("A") == 1 and
            re.findall(r"^opened=([AB]) ", probe, re.M).count("B") == 1,
            "missing test windows or unexpected foreground activity")
    expected = ["start", "hold", "return", "layer", "end"] if holds else ["start", "end"]
    require(re.findall(r"\bpassive-(\w+)", body) == expected and
            re.findall(r"viewer input waiting for link (\S+)", mac) ==
            (["true", "false"] if holds else []), "unexpected hold sequence")
    # Both clocks can release at different times. Require each side to
    # change state inside this trial, without imposing cross-host order.
    require("viewer input waiting for link" not in mac.partition("passive-start")[0] and
            "viewer input waiting for link" not in mac.partition("passive-end")[2] and
            not re.search(r"^(?:release|input-version)=", host.partition("consent=approved")[0] +
                          "\n" + host.partition("stop=viewer-quit")[2], re.M),
            "control boundary outside passive trial")
    versions = re.findall(r"^input-version=.*$", host, re.M)
    release = re.findall(r"^release=.*$", host, re.M)
    result = dict(route="host/udp", single_use=True, passive_ms=elapsed, holds=holds,
                  recoveries=recovered, max_gap_ms=gap, shown=final-shown, commands_after_start=0)
    if not holds:
        require(not require_gap and not versions and not last and
                release == [f"release=viewer-quit source={source} keys=0 buttons=0"] and
                host.index("action=activate") < host.index(release[0]) < host.index("stop=viewer-quit"),
                "no measured interruption or unexpected release")
        return result
    releases = [f"release=link-stalled source={source} keys=0 buttons=0"]
    if after_gap:
        releases.append(f"release=viewer-quit source={source} keys=0 buttons=0")
    require(versions == ["input-version=2 paused=1 manual=0 link=1 activity=none",
                         "input-version=3 paused=0 manual=0 link=0 activity=none"] and
            release == releases and
            host.index("action=activate") < host.index(release[0]) < host.index(versions[0]) <
            host.index(versions[1]) < host.index("stop=viewer-quit"),
            "not an isolated network pause with a clean release")
    held = re.search(r"passive-hold (\d+) shown (\d+) utc (\d+)$", body, re.M)
    back = re.search(r"passive-return (\d+) version 3 shown (\d+) click-required true$", body, re.M)
    layer = re.search(r"passive-layer (\d+) shown (\d+)$", body, re.M)
    require(held and back and layer, "missing hold, reselect notice or new layer")
    t0, f0, when = map(int, held.groups())
    t1, f1 = map(int, back.groups())
    t2, f2 = map(int, layer.groups())
    require(0 <= t0 < t1 <= t2 <= elapsed-2500 and shown <= f0 <= f1 < f2 <= final and
            when >= utc and 0 < last <= min(elapsed, t1-t0+250),
            "inconsistent return or missing fresh frame")
    result.update(held_ms=last, hold_to_return_ms=t1-t0, return_to_layer_ms=t2-t1,
                  waiting_for_selection_ms=elapsed-t2, click_required=True)
    if after_gap:
        result["post_gap"] = check_post_gap(body, host, source, track, keys=after_gap_keys)
        result["commands_after_start"] = len(actions) - 1
        result["commands_during_observation"] = 0
    return result


def single_use(mac, host, probe, samples=50, wheels=240, *, observe=None, progress=False,
               sender=False):
    """A LAN comparison without enrollment, reconnects, or heartbeat injection."""
    require(0 < samples <= 300 and 1 < wheels <= 255, "invalid test sizes")
    require(not progress or observe is not None, "progress requires an observation")
    require(not sender or observe is None, "sender counters require a scroll comparison")
    body = single_body(mac, host, progress=progress)
    if observe is not None:
        require(observe in OBSERVE_SECONDS and body.count("compare-start ") == 1 and
                'compare-start "single" "host/udp"' in body and "active 1 expected 1" in body and
                not re.search(r"observe-(?:injected|reselect|hold|blur)|wheel-|"
                              r'\bop \d+ "(?!(?:text|activate)")', body) and
                not re.search(r"(?m)^input-version=|^op=.* action=(?!(?:activate|text) )", host) and
                not re.search(r"(?m)^(?:down=|up=|modifier=|shift-state=1)", probe),
                "expected an uninterrupted single-window observation")
        result = verify_observation(body, host, probe, observe, False, True, progress=progress)
        if progress:
            return dict(result, single_use=True)
        require(result["misses"] == 0 and len(set(result["input_generation"])) == 1,
                "unexpected interruption in single-use observation")
        return dict(result, reconnects=0, single_use=True)
    require("observe-" not in body, "specify the observation duration")
    return verify_motion(body, probe, 0, samples, wheels, operations(body, host),
                         dict(route="host/udp", reconnects=0, single_use=True),
                         sender_host=host if sender else None)


def verify(mac, host, probe, idle=0, samples=50, wheels=240, *, sender=False):
    require(0 <= idle <= 480 and 0 < samples <= 300 and 1 < wheels <= 255, "invalid test sizes")
    require("FAIL!" not in mac and "PASS   : ViewerTests::liveTrusted()" in mac
            and mac.count(" PAIR ") == 1 and mac.count("quick-complete 10") == 1
            and 'live-pair reverse false direct true days 7 route "host/udp"' in mac,
            "requires one initial pairing and ten successful reconnects")
    startup, viewer, pc, acks = reconnects(mac, host)
    recovery = re.findall(r"heartbeat-recovery hold-ms (\d+) return-ms (\d+) "
                          r"generations (\d+) (\d+) stale-input-blocked true", viewer)
    require(len(recovery) == 1 and int(recovery[0][0]) >= 1900 and
            int(recovery[0][3]) > int(recovery[0][2]), "missing interruption test")
    require(re.findall(r"viewer input waiting for link (\w+)", mac) == ["true", "false"]
            and re.findall(r"input-version=\d+ paused=(\d) manual=0 link=(\d)", pc)
            == [("1", "1"), ("0", "0")], "unexpected pause or incomplete recovery")
    result = dict(route="host/udp", first_layer_ms=[row["first_layer_ms"] for row in startup],
                  startup=startup_stats(startup), recovery_ms=int(recovery[0][1]),
                  reconnects=10, watch_denied=5)
    return verify_motion(viewer, probe, idle, samples, wheels, acks, result,
                         sender_host=pc if sender else None)


def activation_receipts(viewer, console, count):
    """Match the viewer's explicit selections with real key windows, in order."""
    accepted = re.findall(r'\bop (\d+) "activate" true source (\d+) target (\d+)\b', viewer)
    expected = [(op, src) for op, src, dst in accepted if src == dst and int(src)]
    yielded = re.findall(r'\bactivation-yield (\d+) (?:true|false)\b', viewer)
    local = re.findall(r'\bconfirmed_activation op=(\d+) id=(\d+) key=1 active=1\b', console)
    require(len(expected) == len(accepted) == count and
            len(set(yielded)) == count and yielded == [op for op, _ in expected] and
            viewer.count("activation-yield ") == console.count("confirmed_activation ") == count and
            local == expected, "missing, extra or mismatched activation")
    return count


def single_smoke(mac, host, probe, console, *, sender=False, burst=False):
    """L1 has its own fixed sizes. Never infer them from an incomplete L2 log."""
    body = single_body(mac, host)
    require(not burst or sender, "burst requires sender counters")
    result = verify_motion(body, probe, 0, 10, 240 if burst else 30, operations(body, host),
                           dict(route="host/udp", single_use=True, level="L1-4x240" if burst else "L1"),
                           sender_host=host if sender else None, smoke=True)
    if burst:
        require("native_stop_p95_ms" in result.get("scroll_summary", {}),
                "burst needs per-input timelines and visible native redraws")
    result["confirmed_activations"] = activation_receipts(body, console, 2)
    return result


def verify_motion(viewer, probe, idle, samples, wheels, acks, result, *, sender_host=None,
                  smoke=False):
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
    expected = ['compare-profile "balanced"'] if smoke else (
        ['compare-profile "balanced"'] * 2 + ['compare-profile "smooth"'])
    require([p.splitlines()[0] for p in profiles] == expected,
            "expected one balanced smoke run" if smoke else
            "expected two balanced runs and one smooth run")
    rows, actions, rendered = [], [], []
    for profile in profiles:
        blocks = cuts(profile, r"compare-start ")
        require(len(blocks) == 4, "incomplete view series")
        for mode, block in zip(("single", "desktop", "multi", "desktop"), blocks):
            stats = compare_block(block, mode, samples, wheels)
            rendered.append(set(map(int, re.findall(r'wheel-layer "\w+" (\d+) ', block))))
            rows.append(dict(profile=profile.split('"')[1], **stats))
            if actions:
                actions.append("mode")
            actions.extend(["down", "up"] if mode == "desktop" else ["activate"])
            if idle and len(rows) == 1:
                actions.append("text")
            actions.extend(["text"] * (samples + 5) + ["wheel"] * wheels + ["text"])
    require(len({"wheel_inputs" in row for row in rows}) == 1,
            "mixed presence of scroll timelines")
    require(viewer.count("wheel-quality") in (0, len(rows)) and
            viewer.count("wheel-quality") == sum("marker_quality" in row for row in rows),
            "incomplete scroll quality records")
    require(acks == [(action, True) for action in actions], "wrong input sequence")
    messages = check_probe(probe, len(rows), samples, wheels, idle, rendered)
    if sender_host is not None:
        # compare_block above checks the H.264 encoder and decoder on every
        # group. Keep the legacy output schema when tracing was not requested.
        media = [dict(row, codec="H264") for row in rows]
        for row, counters in zip(rows, sender_intervals(sender_host, media, wheels, viewer)):
            row["sender"] = counters
    result.update(scroll_summary(rows, lan=True))
    result.update(groups=rows, samples=samples * len(rows), wheels=wheels * len(rows),
                  wheel_notifications=messages,
                  markers=actions.count("text"))
    return result


def device_page(mac, host, probe):
    """One initial pairing, then view-only and control on separate viewer launches."""
    require("FAIL!" not in mac and mac.count("PASS   : ViewerTests::liveDevicePage()") == 1
            and mac.count("home-launch ") == 3,
            "the page test must finish with only one paired identity")
    viewers, pcs = cuts(mac, r'\bICE "'), cuts(host, r'(?m)^ICE ')
    require(len(viewers) == len(pcs) == 3, "missing or extra page connection")
    methods = re.findall(r"(?m)\bhome-nearby (pin|allow)[ \t]*$", viewers[0])
    nearby = len(methods) == 1
    require(mac.count("home-nearby") == int(nearby) and
            mac.count(" PAIR ") == int(not nearby), "missing or repeated initial pairing")
    method = methods[0] if nearby else "legacy"
    for kind, prompt in (("pin", "Awaiting one nearby code on stdin"),
                         ("allow", "Waiting for explicit local approval on the test PC")):
        require(mac.count(prompt) == int(method == kind), "unexpected pairing prompt")
        if method == kind:
            first = viewers[0]
            require(0 <= first.find(prompt) < first.find("home-nearby " + kind)
                    < first.find("home-launch 0"), "out-of-order nearby approval")
    if nearby:
        require(mac.count("home-choice") == 1 and
                viewers[2].count("home-choice standard") == 1 and
                viewers[2].find("home-choice") > viewers[2].find("home-launch 2"),
                "missing or unexpected Fusion choice")
    scope = 130575 if nearby else 15
    restarted = "home-await-restart" in mac
    for trace, section, marker in ((mac, viewers[0], "home-await-restart"),
                                   (mac, viewers[0], "home-resume-after-restart"),
                                   (host, pcs[0], "qa-home-host-exited")):
        require(trace.count(marker) == section.count(marker) == int(restarted),
                "inconsistent Windows restart evidence")
    if restarted:
        require(viewers[0].find("home-launch 0") < viewers[0].find("home-await-restart")
                < viewers[0].find("home-resume-after-restart") and
                pcs[0].find("stop=viewer-quit") < pcs[0].find("qa-home-host-exited"),
                "host restart out of order")
    fallback = "home-foreground" in mac
    if fallback:
        require(restarted and mac.count("home-foreground") == 1 and
                viewers[2].count("home-foreground desktop-click true") == 1,
                "desktop recovery requires a cold host and an explicit selection")
    control = [("mode", True)]
    if fallback:
        control += [("activate", False), ("mode", True), ("down", True), ("up", True),
                    ("mode", True)]
    control += [("activate", True), ("text", True)]
    expected = [
        (f"0 false true false {scope}", []),
        ("1 true true true 3", [("text", False), ("mode", True), ("text", False)]),
        (f"2 false false true {scope}", control),
    ]
    for viewer, pc, (signature, events) in zip(viewers, pcs, expected):
        require(trial_routes(viewer, pc) == ["host/udp"], "unexpected device page route")
        record = re.findall(r'home-launch (\d+) watch (\w+) fusion (\w+) trusted (\w+) '
                            r'rights (\d+) tucked true\b', viewer)
        require(len(record) == 1 and " ".join(record[0]) == signature,
                "wrong device page action, view, permissions or presentation")
        # A PC click consumes the pending offer directly. Only a submitted
        # code or a subsequent signed connection produces peer=verified.
        local = method == "allow" and record[0][0] == "0"
        require(re.findall(r"(?m)^grants=(\d+)\s*$", pc) == [record[0][-1]]
                and pc.count("consent=approved") == pc.count("stop=viewer-quit") == 1
                and pc.count("peer=verified") == int(not local),
                "device page grant or exit mismatch")
        if nearby:
            require(re.findall(r"(?m)^consent=(\w+)\s*$", pc) == ["pending", "approved"] and
                    pc.find("consent=pending") < pc.find("grants=") < pc.find("consent=approved")
                    < pc.find("stop=viewer-quit"), "out-of-order nearby grant")
        require(operations(viewer, pc) == events, "wrong or repeated device page operation")
    presses = re.findall(r"(?m)^down=(\w+) tick=(\d+)\s*$", probe)
    require(len(presses) == probe.count("down=") == int(fallback),
            "missing or unexpected user press")
    if fallback:
        require(presses[0][0] == "A" and probe.index("down=") < probe.index("marker="),
                "wrong recovery target")
        activations = re.findall(r"(?m)^op=\d+ source=(\d+) geom=\d+ action=activate ok=(\d+)", pc)
        require(len(activations) == 2 and activations[0][0] == activations[1][0],
                "recovered a different window")
    marks = [x for x in probe.splitlines() if "marker=" in x or "wheel=" in x]
    require(len(marks) == 1 and re.fullmatch(r"window=A marker=L foreground=1 shift=0 tick=\d+",
                                             marks[0]) and
            probe.count("destroyed=A") == probe.count("destroyed=B") == 1,
            "wrong target, repeated marker or incomplete cleanup")
    return dict(route="host/udp", pairings=1, pair_method=method, viewer_instances=3, watch_denied=2,
                rejoined_views=["standard", "desktop"], accepted_markers=1,
                host_restarted=restarted, foreground_recovered=fallback)


def continuity(mac, host, probe, seconds, reselect=False, *, strict=False):
    """Reconcile a steady one-operation-at-a-time run, including refusals."""
    require(seconds in OBSERVE_SECONDS, "invalid duration")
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
    return verify_observation(viewer, pc, probe, seconds, reselect, strict)


def verify_observation(viewer, pc, probe, seconds, reselect, strict, *, progress=False):
    start = re.findall(r"observe-start (\d+) utc (\d+) source (\d+) version (\d+)", viewer)
    end = re.findall(r"observe-end (\d+) utc (\d+) sent (\d+) completed (\d+) version (\d+) "
                     r"misses (\d+) recoveries (\d+) max-hold-ms (\d+) gap-ms (\d+)", viewer)
    require(len(start) == viewer.count("observe-start") == 1 and
            len(end) == viewer.count("observe-end") == int(not progress), "missing continuity interval")
    duration, utc, source, version = map(int, start[0])
    require(duration == seconds and version > 0, "wrong duration or initial generation")
    marks = re.findall(r"observe-mark (\d+) at (\d+) op (\d+) accepted (true|false) "
                       r"ack (\d+) layer (-?\d+) version (\d+)", viewer)
    actions = operations(viewer, pc, snapshot=progress)
    numbers = re.findall(r"(?m)^op=(\d+) source=(\d+) geom=(\d+) action=(activate|text) "
                         r"ok=(\d+) target=\d+ epoch=(\d+)", pc)
    if progress:
        # Copy the viewer first. The two independent Windows logs may then
        # have extra activity. Never invent an end record or recovery counts.
        total = done = len(marks)
        last = version
        replies = len(re.findall(r'\bop \d+ "text" true source ', viewer))
        require(strict and not reselect and total and total <= replies <= total + 1 and
                len(actions) == len(numbers) == len(re.findall(r"(?m)^op=", pc)) and
                len(actions) >= replies + 1 and actions[0] == ("activate", True) and
                all(x == ("text", True) for x in actions[1:]) and
                all(int(row[1]) == source and row[2] == numbers[0][2] and row[5] == numbers[0][5]
                    for row in numbers), "unexpected operation during observation")
        actions = actions[:total + 1]
        numbers = numbers[:total + 1]
        elapsed = 1000 * seconds + 28000  # Allow the last frame to arrive after the deadline.
    else:
        elapsed, finish, total, done, last, lost, recovered, hold, gap = map(int, end[0])
        require(1000 * duration <= elapsed <= 1000 * duration + 28000 and finish > utc and
                0 < done <= total and version <= last and lost == recovered,
                "incomplete interval or recovery")
    selected = re.findall(r"observe-reselect (\d+) before (\d+) at (\d+) op (\d+) "
                          r"ack (\d+) version (\d+)", viewer)
    transitions = re.findall(r"observe-(?:hold (\d+) false version (\d+) utc \d+"
                             r"|blur (\d+) op (\d+) version (\d+))", viewer)
    resumed = [(at or focus, gen or version) for at, gen, focus, _, version in transitions]
    blur = [op for _, _, _, op, _ in transitions if op]
    require(numbers and len(blur) == viewer.count("observe-blur") <= 1,
            "missing input or unexpected injected blur")
    if blur:
        # A real operator's focus change must not be claimed as a scripted test.
        require(reselect and
                re.findall(r'op (\d+) "blur" true source (\d+)', viewer) ==
                [(blur[0], str(source))] and
                re.findall(r"(?m)^op=(\d+) source=(\d+) geom=(\d+) action=blur "
                           r"ok=1 target=0 epoch=(\d+)", pc) ==
                [(blur[0], str(source), numbers[0][2], numbers[0][5])],
                "missing focus loss confirmation")
    require(len(selected) == viewer.count("observe-reselect") and
            (not selected or reselect), "unexpected re-selection")
    if reselect:
        require(len(selected) == len(resumed) >= recovered + len(blur),
                "expected one selection after each observed recovery")
    require(len(marks) == viewer.count("observe-mark") == total and
            len(numbers) == len(actions) == total + 1 + len(selected) and actions[0] == ("activate", True) and
            all(int(n[1]) == source and n[2] == numbers[0][2] and n[5] == numbers[0][5]
                for n in numbers), "wrong source, epoch, geometry or count")
    previous, prior_version, delays, acks = -1000, version, [], []
    cursor, picked, previous_end = 1, 0, 0
    recovery_delays, focus_delays, visible_at = [], [], []
    for i, (index, at, op, allowed, ack, frame, gen) in enumerate(marks, 1):
        at, ack, frame, gen = map(int, (at, ack, frame, gen))
        accepted = allowed == "true"
        require(cursor < len(actions), "missing operation")
        if actions[cursor][0] == "activate":
            require(picked < len(selected), "unexpected activation")
            index2, before, when, activation, delay, stamp = map(int, selected[picked])
            resume, new_gen = map(int, resumed[picked])
            require(actions[cursor] == ("activate", True) and
                    activation == int(numbers[cursor][0]) and before == i and
                    index2 == picked + 1 and previous < resume <= when and
                    previous_end <= when <= when + delay <= at and
                    stamp == gen == new_gen and accepted,
                    "invalid recovery or no visible input after re-selection")
            if transitions[picked][3]:
                require(int(numbers[cursor - 1][0]) < int(transitions[picked][3]) < activation,
                        "wrong focus recovery order")
                focus_delays.append(at + frame - resume)
            else:
                recovery_delays.append(at + frame - resume)
            picked += 1
            cursor += 1
        require(cursor < len(actions) and int(index) == i and
                op == numbers[cursor][0] and actions[cursor] == ("text", accepted)
                and previous + 1000 <= at < elapsed and previous_end <= at
                and (not progress or at < 1000 * seconds)
                and prior_version <= gen <= last
                and at + max(ack, frame) <= elapsed and (frame >= 0 if accepted else frame == -1),
                "missing, repeated or unmatched input")
        if accepted:
            delays.append(frame)
            acks.append(ack)
            visible_at.append(at + frame)
        previous, prior_version = at, gen
        previous_end = at + max(ack, frame)
        cursor += 1
    require(cursor == len(actions) and picked == len(selected), "trailing recovery")
    events = [x for x in probe.splitlines() if "marker=" in x or "wheel=" in x]
    ticks = re.findall(r"(?m)^window=A marker=L foreground=1 shift=0 tick=(\d+)\s*$", probe)
    require(len(delays) == done and len(events) == len(ticks) and
            (len(ticks) >= done if progress else len(ticks) == done) and
            list(map(int, ticks)) == sorted(set(map(int, ticks))) and
            probe.count("destroyed=A") == probe.count("destroyed=B") == int(not progress),
            "unexpected, out-of-order or missing visible input")
    checkpoints = [0, *visible_at]
    if not progress:
        checkpoints.append(elapsed)
    longest = max(b - a for a, b in zip(checkpoints, checkpoints[1:]))
    if strict:
        require(total == done, "input refused during strict observation")
        require(len(re.findall(r'\bop \d+ "blur" (?:true|false) source ' + str(source) + r'\b',
                               viewer)) == len(blur), "unplanned focus loss on sample")
        require(longest <= 15000, "long gap with no visible response")
    if progress:
        return dict(status="incomplete", route="host/udp", planned_seconds=seconds,
                    last_visible_ms=visible_at[-1], checked=done, input_generation=version,
                    max_visible_gap_ms=longest, layer_p50_ms=percentile(delays, 50),
                    layer_p95_ms=percentile(delays, 95), max_ack_ms=max(acks))
    return dict(route="host/udp", duration_ms=elapsed, sent=total, completed=done,
                refused=total - done, misses=lost, recoveries=recovered, selections=picked,
                resumed_to_layer_ms=recovery_delays, blur_to_layer_ms=focus_delays,
                max_visible_gap_ms=longest,
                max_hold_ms=hold, max_gap_ms=gap, input_generation=[version, last],
                layer_p50_ms=percentile(delays, 50), layer_p95_ms=percentile(delays, 95),
                max_layer_ms=max(delays), max_ack_ms=max(acks))


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs=3, metavar="LOG",
                        help="Mac log, Windows host log, Windows probe log")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--device-page", action="store_true")
    group.add_argument("--smoke", action="store_true",
                       help="L1: one balanced series, 10 markers and 30 wheels per view")
    group.add_argument("--burst", action="store_true",
                       help="L1: one balanced series, 10 markers and 240 wheels per view")
    parser.add_argument("--activation-log", type=Path,
                        help="match every selection with the real Mac agent key window")
    parser.add_argument("--single-use", action="store_true")
    parser.add_argument("--sender", action="store_true",
                        help="require matching ZP_TRACE_TIMING counters for each scroll group")
    parser.add_argument("--progress", action="store_true",
                        help="check an unfinished --single-use --observe snapshot, viewer copied first")
    group.add_argument("--idle", type=int, default=0, choices=range(481), metavar="SECONDS")
    group.add_argument("--observe", type=int, metavar="SECONDS", help="observe for 10 to 28800 seconds")
    group.add_argument("--passive", type=int, metavar="SECONDS",
                       help="one initial selection, then observe without input for 10 to 1800 seconds")
    parser.add_argument("--require-gap", action="store_true",
                        help="require a measured interruption and a new layer without automatic input")
    parser.add_argument("--after-gap", action="store_true",
                        help="after --require-gap verify a refusal, a new selection and one marker")
    parser.add_argument("--after-gap-keys", action="store_true",
                        help="also require text and both Shift events to be refused before selection")
    parser.add_argument("--reselect", action="store_true",
                        help="check new target selections after a pause in an observation")
    args = parser.parse_args(argv)
    if args.burst and not (args.single_use and args.activation_log and args.sender):
        parser.error("--burst requires --single-use, --activation-log and --sender")
    if args.smoke and (not args.single_use or not args.activation_log):
        parser.error("--smoke requires --single-use and --activation-log")
    if args.activation_log and (not args.single_use or args.observe or args.passive):
        parser.error("--activation-log requires a single-use motion run")
    if args.sender and (args.observe is not None or args.passive is not None or args.device_page):
        parser.error("--sender requires a scroll comparison")
    if args.observe is not None and args.observe not in OBSERVE_SECONDS:
        parser.error("--observe must be between 10 and 28800 seconds")
    if args.passive is not None and (not args.single_use or args.passive not in PASSIVE_SECONDS):
        parser.error("--passive needs --single-use and 10 to 1800 seconds")
    if args.require_gap and args.passive is None:
        parser.error("--require-gap requires --passive")
    if args.after_gap and not args.require_gap:
        parser.error("--after-gap requires --require-gap")
    if args.after_gap_keys and not args.after_gap:
        parser.error("--after-gap-keys requires --after-gap")
    if args.reselect and not args.observe:
        parser.error("--reselect requires --observe")
    if args.single_use and (args.reselect or args.device_page or args.idle):
        parser.error("--single-use supports motion, uninterrupted --observe, or --passive")
    if args.progress and not (args.single_use and args.observe):
        parser.error("--progress requires --single-use --observe")
    return args


def main():
    args = parse_args()
    try:
        texts = (path.read_text(encoding="utf-8-sig", errors="replace") for path in args.logs)
        if args.device_page:
            report = device_page(*texts)
        elif args.passive is not None:
            report = passive_session(*texts, args.passive, require_gap=args.require_gap,
                                     after_gap=args.after_gap, after_gap_keys=args.after_gap_keys)
        elif args.smoke or args.burst:
            report = single_smoke(*texts, args.activation_log.read_text(errors="replace"),
                                  sender=args.sender, burst=args.burst)
        elif args.single_use:
            texts = tuple(texts)
            report = single_use(*texts, observe=args.observe, progress=args.progress,
                                sender=args.sender)
            if args.activation_log:
                report["confirmed_activations"] = activation_receipts(
                    texts[0], args.activation_log.read_text(errors="replace"), 6)
        elif args.observe:
            report = continuity(*texts, args.observe, args.reselect, strict=True)
        else:
            report = verify(*texts, idle=args.idle, sender=args.sender)
        print(json.dumps(report, sort_keys=True))
    except (OSError, ValueError) as error:
        print("FAIL:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
