"""Check livePreparation's independent logs without reading any image.

Keep input files in a private directory. Output only synthetic markers,
operation numbers, and relative timings. Never copy pairing data or titles.
"""

import argparse
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

import check_pointer
from ice_evidence import trial_routes


def require(condition, message):
    if not condition:
        raise ValueError(message)


def native_windows(mac, probe):
    runs = re.findall(r"load-fixture ([a-f0-9]{6,24}) (balanced|smooth) (auto|vp8|avc)\b", mac)
    require(len(runs) == 1, "unknown or duplicate window load settings")
    token, quality, codec = runs[0]
    lines = probe.splitlines()
    require(len(lines) == 11 and lines[0] == f"load_fixture=ready windows=9 token={token}"
            and lines[-1] == "load_fixture=closed", "missing, wrong or interrupted fixture")
    counts = []
    for i, line in enumerate(reversed(lines[1:-1])):
        m = re.fullmatch(rf"sheet={i} painted=(\d+) tick=(\d+)", line)
        require(m and int(m[1]) > 0, "missing test window paint or wrong close order")
        painted, tick = int(m[1]), int(m[2])
        require((tick >= 30 * 60 and painted >= 30) if i < 3 else tick == 0,
                "animation absent or unexpected scrolling window")
        counts.append(painted)
    return dict(quality=quality, codec=codec, paints=counts)


def verify_load_sample(sample, ids, quality=None):
    require(0 <= sample["hostCpu"] and 0 <= sample["macCpu"],
            "invalid CPU interval")
    rows = sample["rows"]
    require(sorted((r["index"], r["source"]) for r in rows) == list(enumerate(ids)),
            "load report unexpected source")
    if quality:
        require(sample["fps"] == {"balanced": 30, "smooth": 60}[quality],
                "wrong frame-rate profile")
        require(sample["streams"] >= len(rows), "invalid number of subscriptions")
        require(all("label" not in row for row in rows), "unexpected window label")


def burst_evidence(mac, host, mode_results, ids):
    restarts = list(re.finditer(r"\bload-burst (\d+) (\d+)[ \t]*\r?$", mac, re.M))
    plans = re.findall(r"\bload-burst-plan (\d+)\s*$", mac, re.M)
    rows = list(re.finditer(r"\bload-tracks (\d+) ([^\r\n]+)", mac))
    if "load-burst" not in mac and "load-tracks" not in mac:
        return {}
    # Pre-existing eight-round logs do not have a plan or per-track samples.
    legacy = "load-burst-plan" not in mac and "load-tracks" not in mac
    require(legacy or (plans in (["8"], ["50"]) and mac.count("load-burst-plan") == 1),
            "invalid multi-window plan")
    count = 8 if legacy else int(plans[0])
    require([int(m[1]) for m in restarts] == list(range(count)) and
            mac.count("load-burst ") == count and mode_results == ["1"] * (count * 2 + 1),
            "incomplete multi-window restart")
    result = {"restart_ms": [int(m[2]) for m in restarts]}
    require(min(result["restart_ms"]) > 0, "invalid restart time")
    if legacy:
        return result
    require([int(m[1]) for m in rows] == list(range(count)) and
            mac.count("load-tracks") == count, "missing published tracks")

    def positions(pattern, text):
        by_track = defaultdict(list)
        for item in re.finditer(pattern, text, re.M):
            by_track[item.groups()].append(item.start())
        return by_track

    published = positions(r"^source=(\d+) track=(\d+) geometry=\d+ ", host)
    shown = positions(r"^metric=geometry_to_layer_ms id=(\d+) track=(\d+) ms=\d+\.\d+\s*$", mac)
    # Each side has an independent clock. Compare order within that log only.
    last, previous_host, previous_mac = 0, -1, mac.index("load-burst-plan")
    for stop, row in zip(restarts, rows):
        line = row[2]
        pairs = re.findall(r"([1-9]\d*)/([1-9]\d*)", line)
        require(len(pairs) == 10 and line == " ".join(f"{a}/{b}" for a, b in pairs)
                and all(len(published[pair]) == 1 for pair in pairs), "unconfirmed video publication")
        order = [published[pair][0] for pair in pairs]
        require(previous_host < order[0] < min(order[1:]), "publication outside its switch")
        require(stop.end() < row.start() and
                all(len(shown[pair]) == 1 and previous_mac < shown[pair][0] < stop.start()
                    for pair in pairs), "missing, late or repeated first frame")
        sources = [int(a) for a, _ in pairs]
        tracks = [int(b) for _, b in pairs]
        require(sources[0] not in ids and sources[1:] == ids and len(set(tracks)) == 10
                and last < tracks[0] < min(tracks[1:]), "stale or unexpected track")
        last, previous_host, previous_mac = max(tracks), max(order), row.end()
    result["fresh_tracks"] = count * 10
    return result


def check_office_grant(host):
    lifecycle = [line for line in host.splitlines() if line.startswith(
        ("consent=", "peer=", "grants=", "stop=", "input-version="))]
    require(lifecycle == ["consent=pending", "peer=verified", "grants=15",
                          "consent=approved", "stop=viewer-quit"], "unexpected office session")
    start, end = host.index("consent=approved"), host.index("stop=viewer-quit")
    require(all(start < row.start() < end for row in
                re.finditer(r"^(?:op|pointer_trace|source)=", host, re.M)),
            "activity outside approved session")


def click_dialogs(mac, host, probe):
    """Match the signed-agent gestures to the exact host activation and dialog sequence."""
    samples = {}
    check_pointer.read(mac, check_pointer.MAC, samples)
    check_pointer.read(host, check_pointer.WIN, samples)
    data = check_pointer.check_samples(samples)
    check_pointer.confirm_probe(data, probe)
    check_office_grant(host)
    verbs = ["tab", "cancel", "tab", "save", "caption", "tab", "discard"]
    gestures = re.findall(r'click-probe "(\w+)" paired (\d+)', mac)
    require(gestures == [(verb, str(key[-1])) for verb, key in zip(verbs, samples)],
            "unexpected click sequence")
    keys = list(samples)
    epoch, owner = keys[0][:2]
    children = [keys[i][1] for i in (1, 3, 6)]
    activations = re.findall(r"confirmed_activation op=(\d+) id=(\d+) key=1 active=1", mac)
    require(len(activations) == 3, "missing activation on Mac")
    require(mac.count("confirmed_activation ") == len(activations),
            "extra activation receipt")
    other = int(activations[1][1])
    require(len({owner, other, *children}) == 5, "missing fresh dialog or focus switch")
    surfaces = {}
    expected_edges = []
    for key, pair in samples.items():
        session, source, track, geometry, version, gesture = key
        require(session == epoch and version == keys[0][4], "click session changed")
        require(surfaces.setdefault(source, (track, geometry)) == (track, geometry),
                "published window changed")
        for edge in ("down", "up"):
            op = pair[edge]["sent"][0]
            expected_edges.append((op, edge, source, gesture))
    edges = [(int(op), edge, int(src), int(gesture)) for op, edge, src, gesture in re.findall(
        r'\bop (\d+) "(down|up)" true source (\d+) target 0 gesture (\d+)', mac)]
    require(edges == expected_edges, "click trace does not match receipts")

    # The viewer intentionally omits successful pointer motion from its log.
    # Permit one such command only between the two edges of the local drag.
    require(len(surfaces) == 4 and len({t for t, _ in surfaces.values()}) == 4,
            "unexpected or reused click target")
    observed, activated = [], []
    published = set()
    previous = 0
    for line in host.splitlines():
        item = re.match(r"source=(\d+) track=(\d+) geometry=(\d+) ", line)
        if item:
            source, track, geometry = map(int, item.groups())
            if source in surfaces:
                require(surfaces[source] == (track, geometry), "wrong dialog publication")
                published.add(source)
        if not line.startswith("op="):
            continue
        item = re.fullmatch(r"op=(\d+) source=(\d+) geom=(\d+) action=(\w+) ok=([01]) "
                            r"target=(\d+) epoch=(\d+)", line)
        require(item, "incomplete host receipt")
        op, src, geom, action, ok, target, session = item.groups()
        source = int(src)
        require(int(session) == epoch and int(op) > previous, "stale or reordered operation")
        previous = int(op)
        if source in surfaces:
            require(source in published and int(geom) == surfaces[source][1],
                    "unknown or stale click target")
        if action in ("visibility", "pulse"):
            continue
        if action == "blur":
            require(ok == "1", "failed focus cleanup")
            continue
        if action == "activate":
            activated.append((op, src))
        observed.append((action, source, int(ok), int(target)))
    require(activations == activated, "wrong activated window")

    def step(kind, window):
        return kind, window, 1, window

    expected = [step("mode", 0), step("activate", owner), step("text", owner)]
    for i, dialog in enumerate(children):
        if i == 1:
            expected.extend([step("activate", other), step("activate", owner)])
        if i == 2:
            expected.extend([step(action, owner) for action in ("down", "move", "up")])
        expected.extend([step("down", owner), step("up", owner), step("followFocus", dialog),
                         ("followFocus", owner, 0, dialog), step("down", dialog),
                         step("up", dialog), step("followFocus", owner)])
    require(observed == expected, "wrong dialog, owner, activation or input sequence")
    return dict(clicks=6, local_drags=1, dialog_visits=3, owner_refusals=3, host_moves=1)


def check_operations(mac, host, probe, case, result):
    replies = re.findall(r'\bop (\d+) "(\w+)" (true|false) source (\d+) target (\d+)', mac)
    handled = re.findall(r"op=(\d+) source=(\d+) geom=\d+ action=(\w+) ok=(\d) target=(\d+)", host)
    if case == "clicks":
        result.update(click_dialogs(mac, host, probe))
        handled = [event for event in handled if event[2] != "move"]
    require(len(replies) == len(handled) > 0, "unmatched operation count")
    previous = 0
    activated = {}
    for ack, event in zip(replies, handled):
        op, src, action, ok, target = event
        require(int(op) > previous, "duplicate operation")
        previous = int(op)
        if action == "activate" and ok == "1":
            activated[op] = target
        else:
            target = "0"
        require(ack == (op, action, str(ok == "1").lower(), src, target), f"mismatch op {op}")
    result["operations"] = len(replies)
    local = re.findall(r"confirmed_activation op=(\d+) id=(\d+) key=(\d)", mac)
    for op, window, _ in local:
        require(activated.get(op) == window, f"wrong proxy op {op}")
    result["host_activations"] = len(activated)
    result["mac_key_observed"] = len({op for op, _, key in local if key == "1"})
    return handled, activated


def dock_keys(mac, host, events, markers, first, second):
    """Bind each AppKit key transition to a track, activation and Windows marker."""
    primary = re.findall(r"\bdock-primary (\d+)\b", mac)
    require(len(primary) == 1 and primary[0] in (first, second), "wrong primary")
    keys = list(re.finditer(
        r"\bdock-key (\d+) op (\d+) track ([1-9]\d*) other ([1-9]\d*) levels 3 [012]$", mac, re.M))
    require(len(keys) == mac.count("dock-key ") == 3 and "dock-not-key" not in mac and
            [key[1] for key in keys] == [first, second, first], "missing key-window transition")
    tracks = {first: keys[0][3], second: keys[0][4]}
    require(tracks[first] != tracks[second], "reused Dock track")
    published = re.findall(r"^source=(\d+) track=(\d+) geometry=\d+ ", host, re.M)
    for window, track in tracks.items():
        require({t for w, t in published if w == window} == {track} and
                {w for w, t in published if t == track} == {window} and
                re.search(rf"\bdecoded {track} \d+ \d+ mapped true\b", mac),
                "mismatched or unpresented Dock track")
    # The first activation is the precondition. Each later menu selection
    # must change both the key window and the independent input recipient.
    targets = [first, second, first]
    chosen = [i for i, e in enumerate(events) if e[2] == "activate" and e[1] in tracks]
    require(len(chosen) == 3, "unexpected Dock activation count")
    expected = []
    for n, (key, pos, target) in enumerate(zip(keys, chosen, targets)):
        op = key[2]
        sibling = second if target == first else first
        require(events[pos] == (op, target, "activate", "1", target) and
                (key[3], key[4]) == (tracks[target], tracks[sibling]),
                "key window and activation differ")
        ack = mac.find(f'op {op} "activate" true source {target} target {target} ')
        require(0 <= ack < key.start(), "key reported without activation")
        if not n:
            continue
        entry = "2/2" if n == 1 else "1/2"
        select = mac.find(f"dock-select {entry} id {target}")
        require(keys[n-1].end() < select < ack, "selection order")
        window = "A" if target == primary[0] else "B"
        mark = window + "2"
        expected.append((window, mark))
        texts = [e for e in events[pos + 1:chosen[n+1] if n == 1 else None] if e[2] == "text"]
        require(len(texts) == 1 and texts[0][1:] == (target, "text", "1", target),
                "wrong text recipient")
        report = mac.find(f'marker "{mark}" op {texts[0][0]} expect true')
        confirm = mac.find(f"dock-confirmed {target}", key.end())
        end = mac.find("dock-select", select + 1) if n == 1 else len(mac)
        require(key.end() < report < confirm < end, "input without observed key window")
    require([(w, m) for w, m, _, _ in markers] == expected, "wrong probe order")
    return {key[2] for key in keys}


def priority_inputs(mac, host, events, expected):
    """Account separately for the initial desktop-to-fusion transition."""
    views = re.findall(r"local-view (desktop|fusion) source ([1-9]\d*)[ \t]*\r?$", mac, re.M)
    require(len(views) == mac.count("local-view") == 1 and
            (not expected or views[0][0] == expected), "missing or mismatched local view")
    view, source = views[0]
    catalogs = re.findall(r"^catalog_start=(\S+)", host, re.M)
    require(catalogs == (["desktop", "fusion"] if view == "fusion" else ["desktop"]),
            "unexpected view transition")
    first = next((i for i, op in enumerate(events) if op[2] == "down"), len(events))
    setup, inputs = events[:first], events[first:]
    before, after = mac.split("local-view")
    require(inputs and all(op[1] == source for op in inputs) and
            f'op {inputs[0][0]} "down" true source ' in after and
            all(f'op {op[0]} "{op[2]}" ' in before for op in setup),
            "late view marker or wrong input target")
    if view == "fusion":
        old, current = host.split("catalog_start=fusion")
        prior = re.findall(r"^source=(\d+) track=", old, re.M)
        require(len(prior) == 1 and source != prior[0] and
                re.search(rf"^source={source} track=", current, re.M) and
                1 <= len(setup) <= 2 and setup[0][1:] == ("0", "mode", "1", "0") and
                (len(setup) == 1 or setup[1][1:] == (prior[0], "visibility", "0", "0")),
                "invalid switch or unexpected action on the prior desktop")
    else:
        require(not setup and re.search(rf"^source={source} track=", host, re.M),
                "wrong original desktop")
    return view, setup, inputs


def local_handoff(mac, host, probe, events, held=False, keyboard=False, setup=(), scroll_view=None,
                  keys=False):
    """One independent input on the desktop probe, with the default quiet period."""
    rows = re.findall(r"local-handoff (\d+) (\d+) (\d+) blocked-ms (\d+)", mac)
    require(len(rows) == 1, "expected one observed local takeover")
    start, paused, resumed, blocked = map(int, rows[0])
    require((start, paused, resumed) == (1, 2, 3) and blocked >= 2700,
            "wrong generations or early hand-back")
    require(re.findall(r"^grants=(\d+)$", host, re.M) == ["15"] and
            host.count("stop=") == 1 and "stop=viewer-quit" in host,
            "unexpected scope or disconnect")
    versions = re.findall(r"^input-version=(\d+) paused=(\d) manual=0 link=0 activity=(\S+)$",
                          host, re.M)
    origins = (("keyboard", "unknown-keyboard") if keyboard else
               ("pointer", "unknown-pointer-absolute", "unknown-pointer-button-or-wheel"))
    require(len(versions) == host.count("input-version=") == 2 and
            [row[:2] for row in versions] == [("2", "1"), ("3", "0")] and
            versions[0][2] in origins,
            "unexpected local takeover source, manual pause or link hold")
    require(mac.count("local-key-fixture") == int(keyboard), "wrong input fixture")
    if versions[0][2] == "unknown-pointer-absolute":
        require("absolute-motion cursor=moved disposition=local" in host,
                "no independent cursor movement observed")
    initial = ("down", "up", "text") if keyboard else ("down", "up", "text", "key")
    denied = ["wheel", "wheel", "zoom", "move"] if scroll_view else []
    if scroll_view == "fusion":
        denied.append("followFocus")
    pointer_count = len(denied)
    if keys:
        denied += ["key", "key"]
    restored = ["down", "up", "text"] + (["wheel"] if scroll_view else [])
    if keys:
        restored += ["key", "key"]
    require([(action, ok) for _, _, action, ok, _ in events] ==
            [(a, "1") for a in initial] +
            [("text", "0")] * 3 + [(a, "0") for a in denied] +
            [(a, "1") for a in restored],
            "unexpected action before or after the priority hold")
    source = events[0][1]
    require(int(source) > 0 and all(src == source and target == (src if ok == "1" else "0")
                                   for _, src, _, ok, target in events),
            "unexpected recipient during local priority")
    before, after = host.split("input-version=2 ", 1)
    during, after = after.split("input-version=3 ", 1)
    n = len(initial)
    require(before.count("release=local-priority") == 1 and
            f"release=local-priority source={source} keys={int(not keyboard)} buttons=0" in before and
            [re.findall(r"^op=(\d+) ", group, re.M) for group in (before, during, after)] ==
            [[e[0] for e in group] for group in ([*setup, *events[:n]], events[n:n+1], events[n+1:])],
            "unexpected remote release or rejection in wrong generation")
    if keyboard:
        # The viewer sent no key events. Verify both Shift edges came to
        # the foreground test window, between the two remote clicks.
        edges = re.findall(r"^(down|up|modifier)=A(?: held=([01]))? tick=(\d+)$", probe, re.M)
        require([(kind, state) for kind, state, _ in edges] ==
                [("down", ""), ("up", ""), ("modifier", "1"), ("modifier", "0"),
                 ("down", ""), ("up", "")] and
                len(re.findall(r"^(?:down|up|modifier)=", probe, re.M)) == 6,
                "missing or additional local key or pointer input")
        ticks = [int(tick) for _, _, tick in edges]
        duration, quiet = ticks[3] - ticks[2], ticks[4] - ticks[3]
        require(ticks == sorted(ticks) and quiet >= 2900 and blocked >= duration + 2700,
                "remote input resumed before the modifier quiet period")
        require(duration >= 3500 if held else duration < 1000, "unexpected modifier duration")
        result = dict(blocked_ms=blocked, held_ms=duration, after_release_ms=quiet,
                      rejected=3, origin=versions[0][2])
        return check_extension(result, host, during, ticks, held)
    clicks = re.findall(r"^down=A tick=(\d+)$", probe, re.M)
    require(len(clicks) == probe.count("down=") == 3 and
            int(clicks[0]) < int(clicks[1]) < int(clicks[2]) and
            int(clicks[2]) - int(clicks[1]) >= 2900, "missing independent click or quiet period")
    result = {"blocked_ms": blocked, "local_to_next_click_ms": int(clicks[2]) - int(clicks[1]),
              "rejected": 3, "origin": versions[0][2]}
    if denied:
        refused = events[n+3:n+3+len(denied)]
        verify_scroll(mac, host, probe, refused, events[-3 if keys else -1][0])
        result.update(rejected=3 + len(denied), blocked_pointer_ops=pointer_count,
                      received_after_selection=1)
        if keys:
            verify_shift_pairs(mac, probe, refused[-2:], events[-2:])
            result.update(blocked_key_ops=2, restored_key_edges=2)
    # Older click traces predate button-up logging. Never infer a release
    # time from them, or accept incomplete edges in a current trace.
    if held or re.search(r"^up=", probe, re.M):
        edges = re.findall(r"^(down|up)=A tick=(\d+)$", probe, re.M)
        require([kind for kind, _ in edges] == ["down", "up"] * 3 and
                len(re.findall(r"^up=", probe, re.M)) == 3, "unmatched mouse edges")
        ticks = [int(tick) for _, tick in edges]
        duration, quiet = ticks[3] - ticks[2], ticks[4] - ticks[3]
        require(ticks == sorted(ticks) and quiet >= 2900 and
                blocked >= duration + 2700, "premature hand-back during or after drag")
        require(duration >= 3500 if held else duration < 1000, "unexpected press duration")
        result.update(held_ms=duration, after_release_ms=quiet)
    return check_extension(result, host, during, ticks if held else [], held)


def verify_scroll(mac, host, probe, rejected, final_op):
    """Prove rejection at the host and exactly one later wheel in the fixture."""
    start, end = "local-scroll-check 3", "local-wheel-after-selection 3"
    positive = f'op {final_op} "wheel" true source '
    require(mac.count("local-scroll-check") == mac.count("local-wheel-after-selection") == 1 and
            all(marker in mac for marker in (start, end, positive)) and
            mac.index("local-handoff") < mac.index(start) < mac.index("local-selection") <
            mac.index(positive) < mac.index(end) < mac.index("PASS   : ViewerTests::livePreparation()"),
            "missing wheel control after target selection")
    for op, src, action, _, _ in rejected:
        require(re.search(rf'^op={op} source={src} geom=\d+ action={action} ok=0 target=0 '
                          r'epoch=\d+ reason=select-after-return$', host, re.M) and
                re.search(rf'op {op} "{action}" false source {src} target 0 [^\n]*'
                          r'reason "select-after-return"$', mac[mac.index(start):mac.index("local-selection")],
                          re.M), "operation not rejected for missing selection")
    received = re.findall(r'^priority-wheel=A horizontal=0 delta=120 ctrl=0 foreground=1 tick=(\d+)$',
                          probe, re.M)
    clicks = re.findall(r"^up=A tick=(\d+)$", probe, re.M)
    require(probe.count("priority-scroll=armed") == 1 and len(clicks) == 3 and
            len(received) == probe.count("priority-wheel=") == 1 and
            int(received[0]) >= int(clicks[-1]) and "destroyed=A" in probe and
            probe.index("priority-scroll=armed") < probe.index("window=A marker=RET") <
            probe.index("priority-wheel=") < probe.index("destroyed=A"),
            "unexpected wheel in the fixture or missing positive control")


def verify_shift_pairs(mac, probe, refused, restored):
    """Relate both acknowledgements to the Shift edges on the foreground probe."""
    pairs = list(re.finditer(r"local-shift-pair (\d+) (\d+) selected (false|true)$", mac, re.M))
    require(len(pairs) == mac.count("local-shift-pair") == 2 and
            [pair.groups() for pair in pairs] == [(refused[0][0], refused[1][0], "false"),
                                                 (restored[0][0], restored[1][0], "true")],
            "missing or mismatched Shift operations")
    require(mac.index(f'op {refused[1][0]} "key" false source ') < pairs[0].start() <
            mac.index("local-selection") < mac.index("local-wheel-after-selection") <
            mac.index(f'op {restored[0][0]} "key" true source ') <
            mac.index(f'op {restored[1][0]} "key" true source ') < pairs[1].start() <
            mac.index("PASS   : ViewerTests::livePreparation()"), "misplaced Shift operations")
    edges = list(re.finditer(r"^modifier=A held=([01]) tick=(\d+)$", probe, re.M))
    require(len(edges) == probe.count("modifier=") == 4 and
            [e[1] for e in edges] == list("1010") and
            probe.index("window=A marker=A0") < edges[0].start() < edges[1].start() <
            probe.index("window=A marker=RET") < probe.index("priority-wheel=A") <
            edges[2].start() < edges[3].start() < probe.index("destroyed=A"),
            "unexpected Shift at the probe or missing release")
    ticks = [int(e[2]) for e in edges]
    clicks = [int(t) for t in re.findall(r"^down=A tick=(\d+)$", probe, re.M)]
    wheel = re.search(r"^priority-wheel=A .* tick=(\d+)$", probe, re.M)
    require(len(clicks) == 3 and wheel and
            clicks[0] <= ticks[0] <= ticks[1] < clicks[-1] <=
            int(wheel[1]) <= ticks[2] < ticks[3], "invalid Shift times")


def check_extension(result, host, during, ticks, held):
    if held:
        # The independent target and host share the Windows monotonic clock.
        extensions = [int(tick) for tick in re.findall(
            r"^local-hold=extended tick_ms=(\d+)$", during, re.M)]
        require(extensions and len(extensions) == host.count("local-hold=") and
                all(ticks[2] + 2900 <= tick <= ticks[3] for tick in extensions),
                "no matching hold at the end of the idle window")
        result["extended"] = len(extensions)
    else:
        require("local-hold=" not in host, "unexpected held input in click test")
    return result


def check(mac, host, probe, case, masked="", ax_refresh=False, backlog=False, restarted="",
          desktop_switch=False, reapprove=False, handback=False, priority_view=None,
          priority_scroll=False, priority_keys=False):
    require(bool(restarted) == (case == "layout-start"), "layout-start requires a separate --restarted log")
    require(not desktop_switch or case == "layout-return", "desktop switch requires layout-return")
    require(not reapprove or desktop_switch, "single-use approvals require a desktop switch")
    require(not backlog or case == "media", "backlog probe belongs to media")
    require(not ax_refresh or case == "agent", "AX refresh belongs to agent")
    require(not handback or case.startswith("priority"), "handback requires a priority test")
    require(not priority_scroll or (case in ("priority-auto", "priority-hold") and
                                    handback and priority_view in ("desktop", "fusion")),
            "scroll recovery requires handback and a pointer priority view")
    require(not priority_keys or priority_scroll, "Shift pairs require pointer recovery")
    require(priority_keys or "local-shift-pair" not in mac, "use --priority-keys for Shift pairs")
    require(priority_scroll or not ("priority-scroll=" in probe or "priority-wheel=" in probe or
                                    "local-scroll-check" in mac or "local-wheel-after-selection" in mac),
            "use --priority-scroll to verify pointer recovery")
    require(priority_view is None or (case.startswith("priority") and
                                      priority_view in ("desktop", "fusion")),
            "view requires a priority test")
    require("0 failed, 0 skipped" in mac and "FAIL!" not in mac, "QtTest incomplete")
    require("PASS   : ViewerTests::livePreparation()" in mac, "missing live test")
    require("consent=pending" in host, "missing consent request")
    routes = trial_routes(mac, host)
    result = {"case": case, "route": routes[-1], "routes": routes}
    if case in ("expired", "denied", "abandoned"):
        require(f"consent={case}" in host, "wrong consent disposition")
        require(not re.search(r"consent=approved|\bsource=|\bop=", host), "activity without consent")
        if case == "expired":
            t = re.search(r"consent-ended-ms (\d+)", mac)
            require(t and 88000 < int(t[1]) < 100000, "wrong expiration")
            result["observed_ms"] = int(t[1])
        return result
    if case == "layout-return":
        stop = "stop=desktop-unavailable" if desktop_switch else "stop=peer-closed"
        boundary = "layout-return reapprove" if reapprove else "layout-return signed-beacon"
        require(host.count("consent=approved") == 2 and
                mac.count(boundary) == 1 and
                mac.count("layout-return signed-beacon") == int(not reapprove) and
                mac.count("layout-return reapprove") == int(reapprove) and
                host.count(stop) == 1, "unexpected rejoin")
        left, right = mac.split(boundary)
        first, last = host.split(stop)
        if reapprove:
            require(mac.count("layout-single-use ") == 2 and
                    left.count("layout-single-use hd") == 1 and
                    right.count("layout-single-use standard") == 1,
                    "missing single-use decisions")
            for half, log in ((left, first), (right, last)):
                require(half.count(" PAIR ") == 1 and
                        half.index(" PAIR ") < half.index("layout-single-use ") and
                        log.count("consent=") == 2 and log.count("consent=pending") == 1 and
                        "consent=approved" in log and
                        log.index("consent=pending") < log.index("consent=approved"),
                        "missing independent approval")
            result["single_use_approvals"] = 2
        if desktop_switch:
            require(left.count("await-desktop-switch hd") ==
                    left.count("desktop-switch-closed hd") ==
                    right.count("desktop-switch-restored standard 15 dpi 96") == 1 and
                    left.index("await-desktop-switch hd") < left.index("desktop-switch-closed hd") and
                    not re.search(r"^desktop=|^stop=peer-closed|^layout=.*ok=0", host, re.M) and
                    host.count("stop=") == 2 and "layout-test abrupt transport loss" not in mac,
                    "mixed interruption, recovery or privileged waiting evidence")
            result["desktop_switch"] = True
        for viewer_log, host_log in ((left, first), (right, last)):
            trial_routes(viewer_log, host_log)
            require(host_log.count("consent=approved") == 1, "wrong approvals")
            if desktop_switch:
                require(not re.search(r"^(op=|source=|video_sender=|catalog_rows=)",
                                      host_log.split("consent=approved")[0], re.M),
                        "operation before the new approval")
        actions, _ = check_operations(left, first, probe, case, result)
        later = {}
        handled, activated = check_operations(right, last, probe, case, later)
        for field, value in later.items():
            result[field] += value
        require((desktop_switch or "layout=transport-loss seconds=30" in first) and
                last.count("layout=delayed-recovery ok=1") == 1 and
                last.index("layout=delayed-recovery ok=1") < last.index("consent=approved") and
                "stop=viewer-quit" in last, "incorrect restoration order")
        require(re.findall(r"^grants=(\d+)$", host, re.M) == ["65551", "15"] and
                [e[3] for e in actions if e[2] == "layout"] == ["0", "1"] and
                [e[3] for e in handled if e[2] == "layout"] == ["0"],
                "one-off layout privilege was not isolated")
        if desktop_switch:
            require(all(sum(e[2:4] == ("text", "1") for e in group) == 1
                        for group in (actions, handled)), "wrong input count across desktop change")
        elapsed = re.search(r"layout-return restored-before-share (\d+)", mac)
        limit = 140000 if reapprove else 30000
        require(elapsed and 0 < int(elapsed[1]) < limit, "rejoin exceeded time limit")
        result["including_approval_ms" if reapprove else "rejoin_ms"] = int(elapsed[1])
    else:
        require(host.count("consent=approved") == 1, "consent not unique")
        handled, activated = check_operations(mac, host, probe, case, result)
    if case == "clicks":
        return result
    if case == "agent":
        require("grants=127\n" in host, "unexpected automation grants")
        require("UIA fixture ready mode=masked" in masked and
                "synthetic-invocations" not in masked, "wrong private fixture")
        require("UIA fixture ready mode=clear" in probe, "missing public fixture")
        counters = re.findall(r"synthetic-invocations=(\d+) edit-changes=(\d+)", probe)
        expected = [("1", "0"), ("1", "1"), ("2", "1"), ("2", "2")]
        if "AppKit Press" in mac:
            require(re.search(r"AppKit Press .*AX   invoke   OK", mac), "AX invocation failed")
            expected.append(("3", "2"))
            result["ax_invokes"] = 1
        if ax_refresh or "first-ax-value" in mac:
            readings = re.findall(r"first-ax-value (\d+) (true|false) ([01]) (\d+)", mac)
            require(result.get("ax_invokes") == 1 and len(readings) == 6,
                    "incomplete AX refresh evidence")
            for i, ((turn, press, value, ms), kind) in enumerate(zip(
                    readings, ("false", "false", "true", "true", "false", "true")), 1):
                require((int(turn), press, int(value)) == (i, kind, i % 2)
                        and 0 < int(ms) < 4000, "wrong first AX value")
            resume = re.findall(r"ax-actions-return (\d+) (\d+)", mac)
            require([turn for turn, _ in resume] == ["2", "5"]
                    and all(2950 <= int(ms) < 6000 for _, ms in resume),
                    "actions did not return after human priority")
            result["actions_restored_ms"] = [int(ms) for _, ms in resume]
            clicks = [(e[2], e[3]) for e in handled if e[2] in ("down", "up")]
            require(clicks == [("down", "1"), ("up", "1")] * 3,
                    "pointer and AX actions not distinct")
            result.update(first_ax_ms=[int(r[3]) for r in readings],
                          pointer_toggles=3, ax_toggles=3)
        require(counters == expected, "unexpected invocations or edits")
        results = re.findall(r"agent-verified ([01]) 2 QSize\((\d+), (\d+)\)", mac)
        require([r[0] for r in results] == ["0", "1"] and
                all(int(w) > 0 and int(h) > 0 for _, w, h in results),
                "missing screenshot or mode")
        result.update(modes=2, mcp_invokes=2, edits=2, private_edits=0)
        return result
    if case == "ax":
        require("grants=95\n" in host, "unexpected AX grants")
        require(re.search(r"Calculator UIA nodes [1-9]\d*", mac), "no Calculator tree")
        calls = re.search(r"AX results (\d+) (\d+)", mac)
        require(calls and int(calls[1]) >= 1 and int(calls[2]) >= 2, "AX incomplete")
        result.update(queries=int(calls[1]), invokes=int(calls[2]))
        return result
    if case == "readonly":
        require("grants=1\n" in host and all(op[3] == "0" for op in handled),
                "a view-only action escaped the gate")
        require("marker=" not in probe and "down=" not in probe, "unexpected input")
        return result
    if case in ("browserload", "browserclose", "windowload"):
        if case == "windowload":
            result.update(native_windows(mac, probe))
        else:
            require("load-fixture" not in mac, "native load requires its independent probe")
        require("grants=15\n" in host, "unexpected grants")
        require("stop=viewer-quit" in host and "delivery failed" not in host,
                "host did not observe a graceful exit")
        ids = [int(n) for n in re.findall(r"load-found \d (\d+) \d+ \d+", mac)]
        result.update(burst_evidence(mac, host, [e[3] for e in handled if e[2] == "mode"], ids))
        closed = [int(e[1]) for e in handled if e[2:4] == ("close", "1")]
        require(0 < len(closed) == len(set(closed)) <= 9, "unexpected close")
        if case == "browserclose":
            return result
        opened = re.findall(r"load-found (\d) (\d+) (\d+) (\d+)", mac)
        require([int(row[0]) for row in opened] == list(range(9)) and
                len(set(ids)) == 9 and closed == ids[::-1], "wrong closed page")
        samples = [json.loads(line) for line in re.findall(r"load-sample (\{.+\})", mac)]
        for total in (9, 3, 1):
            cycles = re.findall(rf"load-cycle {total} (\d) (\d+) (\d+) (\d+) (\d+)", mac)
            require([int(m[0]) for m in cycles] == list(range(5)) and
                    [int(m[1]) for m in cycles] == [ids[k % min(3, total)] for k in range(5)],
                    "activation or resize cycle missing")
            stop = re.search(rf"load-stop {total} (\d+) (\d+)", mac)
            subset = [s for s in samples if s["count"] == total]
            require(stop and int(stop[1]) >= 30000 and int(stop[2]) == len(subset) >= 20,
                    "insufficient continuous measurement")
            frames = re.findall(rf"load-count {total} (\d) (\d+)", mac)
            require([int(f[0]) for f in frames] == list(range(total)) and
                    all(int(f[1]) > 0 for f in frames[:3]),
                    "missing dynamic page")
            for sample in subset:
                verify_load_sample(sample, ids[:total], result.get("quality"))
            result[str(total)] = {"elapsed_ms": int(stop[1]), "samples": len(subset),
                                  "frames": [int(f[1]) for f in frames]}
        require(len(activated) >= 15 and
                sum(e[2:4] == ("resize", "1") for e in handled) >= 30, "missing operation")
        return result
    if case == "edge":
        verified = re.findall(r'verified-edge (\d+) "ZP-([a-f0-9]+)-([AB]-\d+)"', mac)
        require([v[2] for v in verified] == ["A-0", "B-1", "A-02", "B-13", "A-024", "B-135"],
                "unexpected Edge marker")
        require(len(set(x[1] for x in verified)) == 1 and
                len(set(x[0] for x in verified)) == 2 and
                [x[0] for x in verified] == list(activated.values()), "Edge source mismatch")
        require(sum(e[2:4] == ("close", "1") for e in handled) == 2, "missing close")
        return result
    markers = re.findall(r"window=(\w) marker=(\w+) foreground=(\d) shift=(\d)", probe)
    require(len(markers) == probe.count("marker=") > 0, "missing or malformed probe data")
    require(all(f == "1" and s == "0" and m != "BAD" for _, m, f, s in markers),
            "inactive recipient, stale operation, or stuck Shift")
    require("destroyed=A" in probe, "probe did not exit")
    if case in ("dock", "dock-keys"):
        require("grants=15\n" in host and "destroyed=B" in probe, "wrong grant or probe still open")
        apps = re.findall(r"dock-sample (ZP\w+) id (\d+)", mac)
        qualified = re.search(r"dock-qualified (\d+) (\d+)", mac)
        require(qualified and int(qualified[1]) < int(qualified[2]), "two distinct targets required")
        first, second = qualified.groups()
        require(re.findall(r"dock-select (\d/2) id (\d+)", mac) == [("2/2", second), ("1/2", first)]
                and re.findall(r"dock-confirmed (\d+)", mac) == [second, first], "wrong pick order")
        require(all(id_ in activated.values() for _, id_ in apps), "missing application activation")
        inputs = [e[1] for e in handled if e[2:4] == ("text", "1")]
        require(inputs == [second, first] and sorted((w, m) for w, m, _, _ in markers) ==
                [("A", "A2"), ("B", "B2")], "wrong activated window")
        require("stop=viewer-quit" in host, "not disconnected")
        driver = re.findall(r"dock-driver (operator|appkit)", mac)
        require(len(driver) == 1, "missing dock driver")
        observed = case == "dock-keys" or "dock-key " in mac or "dock-primary " in mac
        if observed:
            transitions = dock_keys(mac, host, handled, markers, first, second)
            local = set(re.findall(r"confirmed_activation op=(\d+) id=\d+ key=1\b", mac))
            result["mac_key_observed"] = len(local | transitions)
        result.update(samples=len(apps), dock_choices=2, driver=driver[0],
                      dock_key_transitions=3 if observed else 0)
        return result
    if case == "media":
        require([(m[0], m[1]) for m in markers] == [("A", "S")] + [("A", "L")] * 54,
                "unexpected paint markers")
        sample = re.search(r"input-to-layer samples 50 p50 ([\d.]+) p95 ([\d.]+) p99 ([\d.]+)", mac)
        still = re.search(r"still-committed-ms (\d+)", mac)
        wake = re.search(r"reactivation-ms (\d+)", mac)
        record = re.search(r"video-record (\{.+\})", mac)
        require(sample and still and wake and record, "missing timings")
        stats = json.loads(record[1])
        require(stats["configured"] and stats["encoded"] and stats["decoded"] and
                stats["sourceW"] == 1920 and stats["sourceH"] == 1080, "missing video stats")
        if backlog:
            feedback = re.findall(r"backlog-probe (\d+) (\d+) (\d+)", mac)
            require(len(feedback) == 1 and routes[-1] == "host/udp",
                    "missing single LAN feedback check")
            track, before, after = map(int, feedback[0])
            require(stats.get("track") == track and track > 0 and before + 1 == after
                    and stats.get("delayReports", -1) >= after,
                    "host did not confirm one backlog report on the active track")
            result["backlog_confirmed"] = True
        if stats.get("codec") == "video/H264":
            require(stats["encoder"] == "MediaFoundation" and stats["decoder"] == "VideoToolbox" and
                    stats["efficient"] == stats["decodePower"] == 1 and
                    re.search(r"hardware-recovery \d+ \d+ .*libvpx", mac) and
                    "video fallback=VP8" in host, "unverified acceleration or recovery")
            result["hardware_fallback"] = True
        result.update(input_ms=[float(n) for n in sample.groups()], still_ms=int(still[1]),
                      wake_ms=int(wake[1]), encoder=stats["encoder"], decoder=stats["decoder"])
        return result
    if case == "cycles":
        rows = re.findall(r"round-trip (\d+) fusion-ms (\d+) desktop-ms (\d+) tracks (\d+) elapsed-ms (\d+)", mac)
        require([int(row[0]) for row in rows] == list(range(1, 51)) and
                all(int(row[3]) == int(row[0]) * 2 for row in rows), "missing round trip")
        require([x[3] for x in handled if x[2] == "mode"] == ["1"] * 100, "mode count")
        require(markers == [("A", "A2", "1", "0")] and len(activated) == 2,
                "lost buffered input")
        result.update(trips=len(rows), elapsed_ms=int(rows[-1][4]), tracks=int(rows[-1][3]))
        return result
    if case.startswith("layout"):
        require("grants=65551\n" in host, "wrong layout grants")
        require("layout=panel active=1 excluded=1" in host, "private panel not requested")
        positions = re.findall(r"^observed=A (rect=\S+ dpi=\d+)", probe, re.M)
        original = re.search(r"^opened=A (rect=\S+ dpi=96)", probe, re.M)
        require(original and positions and positions[0] == positions[-1] == original[1]
                and any("dpi=144" in r for r in positions),
                "independent restore check failed")
        expected = ["A:A2"]
        if case == "layout":
            expected.extend(["A:P", "C:C1", "C:D", "A:RET"])
            require("layout=verified" in mac or "layout-verified" in mac, "missing mode switch")
            require("layout=moved child=1" in host and
                    re.search(r"observed=C rect=\S+ dpi=144", probe), "modal did not follow")
            require("panel-hit=16/16 target=1" in probe, "panel did not cover test pixels")
            require(re.search(r"layout-swatch 1[56] / 16", mac), "missing panel pixel evidence")
            require(sum(e[2:4] == ("down", "0") for e in handled) == 1, "panel hit not refused")
            require("stop=viewer-quit" in host, "graceful close not confirmed")
        elif case == "layout-group":
            expected.extend(["A:XP", "A:N", "A:O", "A:A"])
            pids = re.findall(r"^popup-child=(\d+) parent=(\d+)", probe, re.M)
            require(len(pids) == 1 and pids[0][0] != pids[0][1], "wrong popup process")
            children = re.findall(r"layout-child (\w+) id (\d+) owner (\d+) moved (true|false)", mac)
            require([c[0] for c in children] == ["XP", "N", "O", "A"] and
                    len({c[1] for c in children}) == 4 and children[0][2] != "0" and
                    children[1][2] == "0" and children[0][2] == children[2][2] == children[3][2],
                    "missing or misattributed popup")
            require(re.findall(r"picker=(\w+) selected=(\d+) error=(\d+)", probe) ==
                    [("open", "0", "0"), ("save", "0", "0")], "file dialog error")
            require(re.search(r"layout-maximized \d+ \d+", mac) and
                    any(e[2:4] == ("layout", "0") for e in handled), "missing layout rejection")
            apps = re.findall(r"layout-app (\w+) \d+ \d+ to \d+ \d+", mac)
            matches = re.findall(r"layout-matched (\d+)", mac)
            require(len(set(apps)) == len(apps) == len(matches) == len(set(matches)) and
                    f"layout-group-restored {1 + len(apps)} normal and maximized" in mac,
                    "incomplete group restore")
            result.update(apps=apps, children=len(children))
        elif case == "layout-start":
            require("layout=transport-loss seconds=25" in host and
                    "layout=delayed-recovery" not in host and "layout=startup" not in host,
                    "wrong recovery path in original process")
            require(restarted.count("layout=startup-recovery ok=1") == 1 and
                    not re.search(r"consent=|^op=|^source=|layout=.*ok=0", restarted, re.M),
                    "startup did not restore independently")
            require("layout-test abrupt transport loss" in mac, "missing intentional disconnect")
            result["recovered_on_start"] = True
        elif case == "layout-return":
            expected.append("A:RET")
        elif case == "layout-drop":
            require("layout=transport-loss seconds=4" in host, "no restore delay")
        else:
            require("READY FOR HOST CRASH TEST" in mac, "no guard test")
        require([a + ":" + b for a, b, _, _ in markers] == expected, "wrong markers")
        result.update(layout_restored=True, positions=len(positions), input_markers=len(markers))
        return result
    if case in ("priority", "priority-auto", "priority-hold", "priority-key", "priority-key-hold",
                "views"):
        expected_shift = "01010" if priority_keys else "010"
        require(re.findall(r"^shift-state=(\d)$", probe, re.M) == list(expected_shift) and
                probe.count("shift-state=") == len(expected_shift), "wrong Shift sequence")
        require(sum(e[2:4] == ("text", "0") for e in handled) == 3, "missing rejections")
        values = [a + ":" + b for a, b, _, _ in markers]
        if case != "views":
            require(values == ["A:A0", "A:RET"], "wrong input around pause")
            setup = []
            if priority_view or "local-view" in mac:
                view, setup, handled = priority_inputs(mac, host, handled, priority_view)
                result.update(view=view, setup_operations=len(setup), input_operations=len(handled))
            if handback or "local-selection" in mac:
                prompts = re.findall(r"local-selection (\d+) requested true "
                                     r"after-rejection true cleared true[ \t]*\r?$", mac, re.M)
                require(len(prompts) == mac.count("local-selection") == 1 and
                        re.findall(r"local-handoff \d+ \d+ (\d+) blocked-ms \d+", mac) == prompts,
                        "missing selection after handoff or wrong input version")
                offset = 1 + int(priority_scroll) + 2 * int(priority_keys)
                require(len(handled) >= offset, "missing final action")
                last = handled[-offset]
                mark = mac.index("local-selection")
                require(last[2:4] == ("text", "1") and
                        f'op {last[0]} "text" true source ' in mac[:mark] and
                        "PASS   : ViewerTests::livePreparation()" in mac[mark:],
                        "handoff proof must follow the final input")
                result["selection_verified"] = True
            if case != "priority":
                result.update(local_handoff(mac, host, probe, handled,
                                            held=case.endswith("-hold"),
                                            keyboard=case.startswith("priority-key"), setup=setup,
                                            scroll_view=priority_view if priority_scroll else None,
                                            keys=priority_keys))
            else:
                require(re.search(r"paused=1 manual=1.*paused=0 manual=0", host, re.S),
                        "manual pause and resume not observed")
        else:
            require(values == ["A:A2", "A:A3", "A:K"], "wrong recipient")
            require("preview-two-screens-same-session" in mac and
                    "true-resize-position-preserved" in mac, "view coverage missing")
            require("close-veto=A" in probe and "close-veto-then-retry" in mac, "veto not tested")
            for what in ("resize", "close"):
                outcomes = [x[3] for x in handled if x[2] == what]
                require(outcomes == list("1110" if what == "resize" else "101"),
                        f"wrong {what} sequence")
        return result
    if case in ("button", "q", "drop"):
        require(markers[0][:2] == ("A", "A2"), "wrong recipient")
        if case == "drop":
            require("host-loss-observed-ms" in mac, "no loss observation")
        else:
            require(("stop=local-button" if case == "button" else "stop=console-q") in host,
                    "wrong stop reason")
            require(re.search(r"shift-state=1.*shift-state=0", probe, re.S), "stuck Shift")
        return result
    require(case == "all", "unknown case")
    expected = ("A0 A1 A5 B0 B1 B5 RET A2 REC B2 A3 F B3 P C1 D M R X END").split()
    require([m for _, m, _, _ in markers] == expected, "lost, duplicate or wrong marker")
    for window, marker, _, _ in markers:
        recipient = "B" if marker.startswith("B") or marker == "X" else (
            "C" if marker in ("C1", "D") else "A")
        require(window == recipient, "wrong window " + marker)
    require(mac.count('marker "BAD"') == 8 and
            sum(x[2:4] == ("text", "0") for x in handled) == 8, "missing negative tests")
    require(mac.count("matched true") == 7, "missing visible marker")
    require(re.findall(r"shift-state=(\d)", probe) == list("01010"), "wrong Shift sequence")
    require(re.findall(r"down=(\w)", probe) == list("AAABBBA"), "wrong click recipient")
    delay = list(map(int, re.findall(r"click-to-send-ms (\d+)", mac)))
    require(len(delay) == 7 and all(d <= t < d + 500 for t, d in
            zip(delay, [0, 1000, 5000, 0, 1000, 5000, 0])), "invalid click timings")
    original = re.search(r"opened=A (rect=\S+ dpi=\d+)", probe)
    require(original and "moved=A" in probe and "restored=A " + original[1] in probe,
            "position or DPI not restored")
    screens = re.findall(r"^source=(\d+) track=\d+ geometry=\d+ rect=\S+ dpi=(\d+)",
                         host, re.M)[:3]
    require(len(screens) == 3 and screens[0] == screens[2] and
            screens[0][0] != screens[1][0], "unexpected display sequence")
    for index, win in enumerate("AB"):
        dpi = re.search("opened=" + win + r" rect=\S+ dpi=(\d+)", probe)
        require(dpi and screens[index][1] == dpi[1], "wrong screen DPI")
    result["click_to_send_ms"] = delay
    result["accepted_markers"] = len(expected)
    result["rejected_markers"] = 8
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("case", choices=("all views priority priority-auto priority-hold priority-key priority-key-hold "
                                    "readonly edge button q drop expired denied "
                                    "abandoned ax agent clicks media browserload browserclose windowload "
                                    "cycles layout layout-drop layout-crash layout-return "
                                    "layout-start layout-group dock dock-keys").split())
    p.add_argument("mac", type=Path)
    p.add_argument("host", type=Path)
    p.add_argument("probe", nargs="?", type=Path)
    p.add_argument("--masked", type=Path)
    p.add_argument("--restarted", type=Path)
    p.add_argument("--ax-refresh", action="store_true")
    p.add_argument("--backlog", action="store_true")
    p.add_argument("--handback", action="store_true",
                   help="require the viewer to keep the click hint until new input succeeds")
    p.add_argument("--priority-view", choices=("desktop", "fusion"),
                   help="verify the takeover stayed on the expected view and source")
    p.add_argument("--priority-scroll", action="store_true",
                   help="verify rejection of gestures until an explicit selection and a fresh wheel")
    p.add_argument("--priority-keys", action="store_true",
                   help="also verify a blocked Shift pair and both fresh edges after selection")
    p.add_argument("--desktop-switch", action="store_true",
                   help="require interruption of a one-off HD grant before the ordinary rejoin")
    p.add_argument("--reapprove", action="store_true",
                   help="require two independent single-use approvals with --desktop-switch")
    args = p.parse_args()
    try:
        texts = [path.read_text(encoding="utf-8-sig", errors="replace") if path else ""
                 for path in (args.mac, args.host, args.probe)]
        masked = args.masked.read_text(encoding="utf-8-sig") if args.masked else ""
        restarted = args.restarted.read_text(encoding="utf-8-sig") if args.restarted else ""
        print(json.dumps(check(*texts, args.case, masked, args.ax_refresh, args.backlog, restarted,
                               desktop_switch=args.desktop_switch, reapprove=args.reapprove,
                               handback=args.handback, priority_view=args.priority_view,
                               priority_scroll=args.priority_scroll, priority_keys=args.priority_keys),
                         sort_keys=True))
    except (ValueError, OSError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
