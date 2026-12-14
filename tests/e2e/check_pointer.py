"""Check a single pair of private Zephpane click traces without echoing log lines."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys


LOCAL = {"local-still", "local-moved", "local-fit", "local-minimize"}
MAC = LOCAL | {"event", "dispatch", "sent", "ack", "layer", "rejected",
               "discarded", "unsent"}
WIN = {"received", "queued", "caption", "ribbon-tap", "same-child", "other-child", "push"}
WITHOUT_OP = LOCAL | {"event", "dispatch", "layer", "discarded", "unsent"}
ROW = re.compile(
    r"pointer_trace=([a-z-]+) edge=(down|up) epoch=(\d+) source=(\d+)"
    r" track=(\d+) geometry=(\d+) version=(\d+) gesture=(\d+) op=(\d+) us=(\d+)"
)


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def read(text, allowed, samples):
    for line in text.splitlines():
        if "pointer_trace=" not in line:
            continue
        match = ROW.fullmatch(line.strip())
        require(match is not None, "incomplete or mixed trace record")
        stage, edge, *fields = match.groups()
        require(stage in allowed, "unknown stage or reversed files")
        *key, op, time = map(int, fields)
        require(all(0 < x < 2**53 for x in key) and op < 2**53,
                "invalid gesture metadata")
        require((stage in WITHOUT_OP) == (op == 0), "invalid operation number")
        if stage in LOCAL:
            require(edge == "down", "local action without down")
        if stage in {"push", "layer", "ribbon-tap", "same-child", "other-child"}:
            require(edge == "up", "unexpected stage before release")
        events = samples.setdefault(tuple(key), {"down": {}, "up": {}})[edge]
        require(stage not in events, f"duplicate {edge} {stage}")
        events[stage] = (op, time)


def check_edge(events, edge, used):
    for stage in ("discarded", "unsent", "rejected"):
        require(stage not in events, f"{edge} {stage}")
    for stage in ("event", "dispatch", "sent", "received", "ack"):
        require(stage in events, f"{edge} missing {stage}")
    route = {"queued", "caption", "ribbon-tap"} & events.keys()
    require(len(route) == 1, f"{edge} missing or ambiguous Windows route")
    route = route.pop()
    op = events["sent"][0]
    require(all(n == op or n == 0 for n, _ in events.values()), "operation mismatch")
    require(op not in used, "operation reused")
    used.add(op)
    times = {k: v[1] for k, v in events.items()}
    # Never subtract timestamps from different computers.
    require(times["event"] <= times["dispatch"] <= times["sent"] <= times["ack"],
            f"{edge} Mac order")
    require(times["received"] <= times[route], f"{edge} Windows order")
    if "layer" in times:
        require(times["layer"] >= times["dispatch"], "premature layer")
    if "push" in times:
        require(route in ("queued", "ribbon-tap") and times["push"] >= times[route],
                "premature push")
    return route, times


def check(viewer, host, expect=None):
    samples = {}
    read(viewer, MAC, samples)
    read(host, WIN, samples)
    return check_samples(samples, expect)


def check_samples(samples, expect=None):
    require(samples, "empty traces")
    result = []
    used = set()
    for i, pair in enumerate(samples.values(), 1):
        try:
            route, down = check_edge(pair["down"], "down", used)
            end, up = check_edge(pair["up"], "up", used)
            tap = route == "caption" and end == "ribbon-tap"
            require(route == end or tap, "down/up routed differently")
            require(pair["down"]["sent"][0] < pair["up"]["sent"][0] and
                    down["event"] <= up["event"] and down[route] <= up["received"],
                    "release before press")
            child = {"same-child", "other-child"} & up.keys()
            local = LOCAL & down.keys()
            if route == "queued":
                require(len(child) == 1 and not local, "inconsistent click delivery")
                kind = "click"
            elif tap:
                require(not child and local <= {"local-still"}, "tap on moving title")
                kind = "ribbon-tap"
            else:
                require(not child and len(local) <= 1, "inconsistent caption delivery")
                kind = next(iter(local), "caption")
            record = {"kind": kind, "edges_queued": 2 if route == "queued" or tap else 0}
            if child:
                record["same_child"] = "same-child" in child
            for name, points, delivery in (("down", down, route), ("up", up, end)):
                record[name + "_to_ack_ms"] = (points["ack"] - points["event"]) / 1000
                record[name + "_host_ms"] = (points[delivery] - points["received"]) / 1000
            if "push" in up:
                record["up_to_next_push_ms"] = (up["push"] - up[end]) / 1000
            if "layer" in up:
                record["up_to_next_layer_ms"] = (up["layer"] - up["event"]) / 1000
            result.append(record)
        except ValueError as error:
            raise ValueError(f"gesture {i} {error}") from error
    if expect:
        require([r["kind"] for r in result] == expect.split(","),
                "unexpected number or type of gestures")
    return result


def confirm_probe(data, log):
    """Check the independent record of native down, up, and BN_CLICKED."""
    routes = ["click"] * 4 + ["local-moved"] + ["click"] * 2
    require([row["kind"] for row in data] == routes, "expected six clicks and a local drag")
    require(all(row.get("same_child", True) for row in data), "release on different control")
    lines = [s.strip() for s in log.splitlines() if "click_probe=" in s]
    require(len(lines) == 20 and lines[0] == "click_probe=ready"
            and lines[-1] == "click_probe=pass actions=6", "native probe did not finish exactly once")
    previous = 0
    for n, control in enumerate((1, 2, 1, 3, 1, 4)):
        stamps = []
        for step in range(3):
            row = lines[1 + 3*n + step]
            item = re.fullmatch(
                rf"click_probe=edge control={control} step={step} ordinal={n+1} tick=(\d+)", row)
            require(item is not None, f"wrong native event at click {n+1} step {step}")
            tick = int(item.group(1))
            require(tick >= previous, "native event clock moved backwards")
            previous = tick
            stamps.append(tick)
        # These are native Windows tick differences, not end-to-end latency.
        data[n if n < 4 else n+1]["native_down_to_action_ms"] = stamps[2]-stamps[0]


def self_test(binary):
    def sample(role, setting="1"):
        env = dict(os.environ)
        if setting:
            env["ZP_TRACE_POINTER"] = setting
        else:
            env.pop("ZP_TRACE_POINTER", None)
        return subprocess.run([str(binary.resolve()), "--trace-" + role],
                              env=env, check=True, capture_output=True, text=True).stderr

    for setting in ("", "0", "yes", "10"):
        require(not sample("viewer", setting), "trace must explicitly opt in")
    viewer, host = sample("viewer"), sample("host")
    result = check(viewer, host, "click,local-moved")
    require(result[0]["same_child"] and result[1]["edges_queued"] == 0, "wrong route")
    tap_host = host.replace("=caption edge=up", "=ribbon-tap edge=up")
    still = viewer.replace("=local-moved ", "=local-still ")
    require(check(still, tap_host, "click,ribbon-tap")[1]["edges_queued"] == 2,
            "stationary title tap not queued")
    cases = [
        (viewer, tap_host, None),
        (still, tap_host.replace("=caption ", "=ribbon-tap "), None),
        (still, tap_host.replace("=queued edge=up", "=ribbon-tap edge=up"), None),
        (still.replace("=local-still ", "=local-fit "), tap_host, None),
        ("", "", None), (host, viewer, None), (viewer, "", None),
        (viewer, host + host, None), (viewer + viewer, host, None),
        (viewer.replace("=ack ", "=rejected ", 1), host, None),
        (viewer, host.replace("op=14 ", "op=15 ", 1), None),
        (viewer, host.replace("source=6 ", "source=7 ", 1), None),
        (viewer, host.replace("=queued ", "=caption ", 1), None),
        (viewer, host.replace("=caption ", "=queued "), None),
        (viewer, host.replace("edge=up", "edge=down"), None),
        (viewer, host.replace("version=2 ", "version=1 "), None),
        (viewer, host, "click"), (viewer, host[:-5] + "!", None),
    ]
    for index, case in enumerate(cases):
        try:
            check(*case)
        except ValueError:
            continue
        raise ValueError(f"accepted failing case {index}")
    rows = ["click_probe=ready"]
    for n, button in enumerate((1, 2, 1, 3, 1, 4)):
        for step in range(3):
            rows.append(f"click_probe=edge control={button} step={step} ordinal={n+1} tick={n*100+step*10}")
    rows.append("click_probe=pass actions=6")
    log = "\n".join(rows)
    events = [result[i].copy() for i in (0, 0, 0, 0, 1, 0, 0)]
    confirm_probe(events, log)
    require(events[5]["native_down_to_action_ms"] == 20 and
            "native_down_to_action_ms" not in events[4], "wrong local measurement")
    faults = [(events[:-1], log), (events[::-1], log),
              (events, log.replace("control=4", "control=3", 1)),
              (events, log.replace("tick=110", "tick=99")),
              (events, log+"\n"+rows[-1]), (events, "\n".join(rows[1:])),
              (events, "\n".join(rows[:7]+rows[8:])),
              (events, log.replace("pass", "incomplete")),
              ([dict(events[0], same_child=False)] + events[1:], log)]
    for i, (trial, record) in enumerate(faults):
        try:
            confirm_probe(trial, record)
        except ValueError:
            continue
        raise ValueError(f"accepted failing native control case {i}")
    print(f"pointer trace OK, 4 disabled settings, {len(cases)} trace and {len(faults)} native negative cases")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("viewer", nargs="?", type=Path)
    parser.add_argument("host", nargs="?", type=Path)
    parser.add_argument("--expect", help="comma-separated routes, e.g. click,local-moved")
    parser.add_argument("--probe", type=Path, help="click_probe native control log for the clicks scenario")
    parser.add_argument("--self-test", type=Path, metavar="POINTER_TEST")
    args = parser.parse_args()
    try:
        if args.self_test:
            self_test(args.self_test)
        elif args.viewer and args.host:
            data = check(args.viewer.read_text(errors="replace"),
                         args.host.read_text(errors="replace"), args.expect)
            if args.probe:
                confirm_probe(data, args.probe.read_text(encoding="utf-8-sig", errors="replace"))
            print(json.dumps(data, indent=2))
        else:
            parser.error("provide viewer and host logs or --self-test")
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        print("pointer check failed", exc, file=sys.stderr)
        sys.exit(1)
