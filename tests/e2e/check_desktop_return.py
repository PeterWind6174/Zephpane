"""Cross-check desktop return, optionally with an independent Windows probe."""

import argparse
import json
from pathlib import Path
import re
import sys

from check_trusted_live import cuts, operations, require
from ice_evidence import trial_routes


def check_probe(mac, probe, views, initial_marks=0):
    sample = re.findall(r'\breturn-sample (\d+)\b', mac)
    require(len(sample) == 1 and len(sample[0]) <= 8
            and int(sample[0]) <= 0xffffff and 6 <= bin(int(sample[0])).count("1") <= 18
            and sample == re.findall(r"^return-sample=(\d+)$", probe, re.M),
            "wrong desktop sample")
    marks = re.findall(r"^window=A marker=(L|CLICK) foreground=1 shift=0 tick=(\d+)$",
                      probe, re.M)
    expected = ["L"] * initial_marks + ["L" if v == "standard" else "CLICK" for v in views]
    require([s for s, _ in marks] == expected and probe.count("marker=") == len(expected),
            "unexpected desktop feedback")
    ticks = [int(t) for _, t in marks]
    require(ticks[0] > 0 and ticks == sorted(set(ticks)) and
            probe.count("opened=A ") == probe.count("destroyed=A") == 1 and
            probe.index("opened=A ") < probe.index("marker=") and
            probe.rindex("marker=") < probe.index("destroyed=A"), "invalid sample lifetime")


def feedback(client, pc, index, view, epoch, version, initial_marks=0):
    expected = [("text", False)] + (
        [("activate", True), ("text", True)] if view == "standard"
        else [("down", True), ("up", True)])
    require(operations(client, pc) == expected, "missing or extra desktop input")
    info = re.findall(rf"desk-feedback {index} blocked (\d+) selected (\d+) feedback (\d+) "
                      r"layer-ms (\d+) track (\d+) paint ([01]) ([01])\b", client)
    require(len(info) == 1, "missing feedback or frame change")
    blocked, selected, response, elapsed, track, before, after = map(int, info[0])
    require(0 < blocked < selected < response and 0 < elapsed <= 10000 and
            track > 0 and before == (index + initial_marks) % 2 and before != after,
            "invalid operation order or unchanged frame")
    resumed = pc.split("desktop=resumed", 1)[1]
    sent = re.findall(r"^op=(\d+) source=(\d+) geom=(\d+) action=(\w+) ok=[01] "
                      r"target=\d+ epoch=(\d+)(.*)$", resumed, re.M)
    require(len(sent) == 3 and len(re.findall("^op=", resumed, re.M)) == 3
            and [int(m[0]) for m in sent] == [blocked, selected, response]
            and len({(m[1], m[2]) for m in sent}) == 1
            and all(int(m[4]) == epoch for m in sent)
            and [m[5] for m in sent] == [" reason=select-after-return", "", ""],
            "unbound action, wrong epoch or refusal reason")
    activations = re.findall(r"^activation=desktop-return .*$", resumed, re.M)
    if view == "desktop":
        confirmation = f"activation=desktop-return confirmed=1 op={selected}"
        require(activations == [confirmation] and
                resumed.index(f"\nop={blocked} ") < resumed.index(confirmation) <
                resumed.index(f"\nop={selected} "),
                "desktop target was not confirmed before the first press")
    else:
        require(not activations, "unexpected whole-desktop selection")
    source, geom = sent[0][1:3]
    ready = pc.split("desktop=ready", 1)[1].split(f"op={blocked} ", 1)[0]
    require(int(geom) > 0 and
            re.search(rf"^source={source} track={track} geometry={geom} ", ready, re.M)
            and re.search(rf"^input-version={version} paused=0 manual=0 link=0\b", ready, re.M),
            "feedback not bound to a fresh input target")
    events = client.split("desk-resumed", 1)[1].split("desk-feedback", 1)[0]
    require(re.search(rf'op {blocked} "text" false source {source} target 0 gesture 0 '
                      r'reason "select-after-return"', events)
            and re.findall(r'\bop (\d+) "\w+" (?:true|false) source', events)
            == [str(blocked), str(selected), str(response)], "viewer feedback mismatch")
    return dict(blocked_before_selection=True, selection=expected[1][0],
                feedback_ms=elapsed, frame_changed=True)


def transition(client, pc, index, view, first, route, expect_feedback, initial_marks=0):
    """Cross-check one ordinary-desktop interruption on the original connection."""
    require(re.findall(r'^desktop=(\S+)', pc, re.M) == ["waiting", "ready", "resumed"],
            "host did not complete exactly one desktop return")
    events = re.findall(r"\b(?:desk-\w+|startup desktop\w+)", client)
    require(events == ["desk-await", "startup desktopWait", "desk-parked",
                       "startup desktopReady", "startup desktopRequested",
                       "startup desktopRestored", "desk-resumed"]
            + (["desk-feedback"] if expect_feedback else []),
            "viewer transition order mismatch")
    times = [int(x) for x in re.findall(r"\bstartup desktop\w+ (\d+)", client)]
    require(len(times) == 4 and times == sorted(times), "invalid timestamps")
    wait, ready, requested, restored = times
    require(first <= wait and 400 <= ready - wait <= requested - wait < 120000
            and restored - requested < 10000, "invalid transition duration")
    before = re.search(rf'desk-await {index} "{view}" epoch (\d+)', client)
    parked = re.search(rf"desk-parked {index} (\d+)", client)
    require(before and parked and int(parked[1]) == int(before[1]) + 1,
            "old or missing session epoch")
    after = re.search(rf"desk-resumed {index} new-layer-ms (\d+) "
                      rf'versions (\d+) (\d+) route "{re.escape(route)}"', client)
    require(after and 0 < int(after[2]) < int(after[3]) <= 0xffffffff
            and 0 < int(after[1]) <= 20000 and restored - requested <= int(after[1]) + 1,
            "missing new frame or input generation")
    away = pc.split("desktop=waiting", 1)[1].split("desktop=resumed", 1)[0]
    require(not re.search(r"^(?:op=|grants=|release=|agent=)", away, re.M),
            "activity during desktop pause")
    result = dict(view=view, first_ms=first, wait_ms=ready - wait,
                  verify_ms=restored - requested, new_layer_ms=int(after[1]),
                  versions=list(map(int, after.group(2, 3))))
    if expect_feedback:
        result.update(feedback(client, pc, index, view, int(parked[1]) + 1,
                               int(after[3]), initial_marks))
    return result


def verify(mac, host, views, probe=None):
    require(1 <= len(views) <= 8 and set(views) <= {"standard", "desktop"},
            "invalid view sequence")
    require(mac.count("PASS   : ViewerTests::liveTrusted()") == 1 and
            mac.count("Totals: 3 passed, 0 failed, 0 skipped") == 1 and
            not re.search("FAIL!|QFATAL|desktopUnavailable|desktopTimeout", mac),
            "fixture did not complete")
    runs = cuts(mac, r"\bstartup start 0\b")
    servers = cuts(host, r"(?m)^ICE ")
    require(len(runs) == len(views) + 1 and len(servers) >= len(runs),
            "connection count mismatch")
    # Earlier completed pairings may share the isolated workspace. Require
    # exact address and port matches on both sides for this entire trial.
    servers = servers[-len(runs):]
    require('live-pair reverse false direct true' in runs[0], "missing direct pairing")
    if probe is not None:
        check_probe(mac, probe, views)
    else:
        require("desk-feedback" not in mac and "return-sample" not in mac,
                "feedback trial needs --probe")
    result = []
    for index, (client, pc) in enumerate(zip(runs, servers), -1):
        require(trial_routes(client, pc) == ["host/udp"], "unexpected route")
        states = re.findall(r"^(?:consent|peer|grants|desktop|stop)=\S+", pc, re.M)
        expected = ["consent=pending", "peer=verified", "grants=15", "consent=approved"]
        if index >= 0:
            expected += ["desktop=waiting", "desktop=ready", "desktop=resumed"]
        require(states == expected + ["stop=viewer-quit"], "host state or grant mismatch")
        if index < 0:
            require("desk-" not in client, "unexpected pause during first pairing")
            continue
        view = views[index]
        opening = re.findall(
            rf'quick-session {index + 1} "{view}" watch false signed-beacon true '
            r'route "host/udp" open-ms (\d+) first-layer-ms (\d+) '
            r'connected true displayed true', client)
        require(len(opening) == client.count("quick-session") == 1,
                "missing signed quick entry")
        opened, first = map(int, opening[0])
        require(0 < opened <= first, "invalid opening time")
        result.append(transition(client, pc, index, view, first, "host/udp", probe is not None))
    return dict(route="host/udp", returns=result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("viewer", type=Path)
    parser.add_argument("host", type=Path)
    parser.add_argument("--views", default="standard,desktop")
    parser.add_argument("--probe", type=Path, help="completed --compare-return probe log")
    args = parser.parse_args()
    try:
        result = verify(args.viewer.read_text(encoding="utf-8"),
                        args.host.read_text(encoding="utf-8"), args.views.split(","),
                        args.probe.read_text(encoding="utf-8") if args.probe else None)
    except (ValueError, OSError) as error:
        print("Incomplete desktop return:", error, file=sys.stderr)
        return 1
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
