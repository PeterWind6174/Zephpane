"""Verify a single host trace from the ribbon menu / Escape trial.

The host never logs key values. Visually verify the actual menu, Escape
and the document content on both computers in addition to this check.
"""
import argparse
import json
from pathlib import Path
import sys

from check_pointer import WIN, read


class MenuError(ValueError):
    pass


def require(ok, reason):
    if not ok:
        raise MenuError(reason)


def check(text, expected, owners):
    require(0 < owners <= expected, "invalid expected counts")
    traces = {}
    read(text, WIN, traces)
    events, releases, modified, seen = [], [], set(), set()
    for i, line in enumerate(text.splitlines()):
        if not line.startswith(("op=", "release=", "pointer-modifiers ", "input-version=")):
            continue
        row = dict(field.split("=", 1) for field in line.split() if "=" in field)
        if "input-version" in row:
            events.append((i, {"action": "handover"}))
        elif "release" in row:
            releases.append((i, row))
        elif line.startswith("pointer-modifiers "):
            modified.add(row["op"])
        else:
            op = int(row["op"])
            require(op > 0 and op not in seen, "duplicate or invalid operation")
            seen.add(op)
            if row["action"] not in {"blur", "move"}:
                events.append((i, row))

    focus = [i for i, (_, r) in enumerate(events) if r["action"] == "followFocus"]
    require(len(focus) == 2 * expected, "missing or extra focus transition")
    pressed = {}
    for signature, pair in traces.items():
        if "received" in pair["down"]:
            op = pair["down"]["received"][0]
            require(op not in pressed, "ambiguous press")
            pressed[op] = (signature, pair)
    docs, children = set(), set()
    confirmed = set()
    cleanups = changes = 0
    for pos in focus[::2]:
        require(pos >= 2, "no opening click")
        group = events[pos-2:pos+4]
        rows = [r for _, r in group]
        require([r["action"] for r in rows] ==
                ["down", "up", "followFocus", "key", "key", "followFocus"],
                "expected click, menu focus, one key pair and document focus")
        down, up, popup = rows[:3]
        doc, child = down["source"], popup["source"]
        require(int(doc) > 0 and int(child) > 0 and doc != child and child not in children,
                "no fresh menu")
        docs.add(doc)
        children.add(child)
        changes += down["op"] in modified
        require(len({r["epoch"] for r in rows}) == 1 and int(popup["geom"]) > 0 and
                all(int(a["op"]) < int(b["op"]) for a, b in zip(rows, rows[1:])),
                "session change or reordered operation")
        signature, pair = pressed[int(down["op"])]
        require((int(down["epoch"]), int(doc), int(down["geom"])) ==
                (signature[0], signature[1], signature[3]) and
                "caption" not in pair["down"] and
                not {"caption", "ribbon-tap"} & pair["up"].keys() and
                pair["down"].get("queued", (0,))[0] == int(down["op"]) and
                pair["up"].get("received", (0,))[0] == int(up["op"]) and
                ("queued" not in pair["up"] if up["ok"] == "0" else
                 pair["up"].get("queued", (0,))[0] == int(up["op"])),
                "click mapping or delivery")
        for n, (line, r) in enumerate(group):
            ref = popup if 2 <= n <= 4 else down
            require(r["source"] == ref["source"] and r["geom"] == ref["geom"],
                    "wrong window or geometry")
            if r["ok"] == "1":
                require("released" not in r and r["target"] == r["source"],
                        "wrong input target")
                continue
            require(n in (1, 4) and r["ok"] == "0" and r.get("released") == "1",
                    "operation rejected without confirmed cleanup")
            count = sum(group[n-1][0] < at < line and rel["source"] == r["source"] and
                        rel["release"] in {"foreground-lost", "target-destroyed"} and
                        (rel["keys"], rel["buttons"]) ==
                        (("0", "1") if n == 1 else ("1", "0"))
                        for at, rel in releases)
            require(count == 1, "missing or duplicate cleanup")
            confirmed.add(line)
            cleanups += 1
    require(len(docs) == owners and docs.isdisjoint(children), "unexpected owner set")
    # Allow switching documents and testing navigation between menus, but
    # never skip an intervening failure, handover or mode change.
    trial = events[focus[0]-2:focus[-1]+1]
    require(all(row.get("epoch") == trial[0][1]["epoch"] and
                (row.get("ok") == "1" or index in confirmed)
                for index, row in trial), "interrupted or rejected input between menus")
    return dict(menus=expected, owners=owners, modified=changes, released=cleanups)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--menus", type=int, required=True)
    parser.add_argument("--owners", type=int, required=True)
    args = parser.parse_args()
    try:
        print(json.dumps(check(args.log.read_text(encoding="utf-8", errors="replace"),
                               args.menus, args.owners)))
    except MenuError as exc:
        sys.exit(str(exc))
    except (KeyError, OSError, ValueError):
        sys.exit("incomplete host evidence")
