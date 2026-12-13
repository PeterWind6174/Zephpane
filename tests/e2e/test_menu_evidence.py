"""Check the menu trial ledger against synthetic and damaged receipts."""
import unittest

from check_menu import check


def menu():
    def mark(stage, edge, op):
        return (f"pointer_trace={stage} edge={edge} epoch=97 source=3 track=4 "
                f"geometry=2 version=2 gesture=8 op={op} us={op*1000}")

    def action(op, source, kind, ok=1):
        return (f"op={op} source={source} geom=2 action={kind} ok={ok} "
                f"target={source if ok else 0} epoch=97" + ("" if ok else " released=1"))

    return "\n".join([
        mark("received", "down", 20), "pointer-modifiers shift=0 ctrl=1 op=20",
        mark("queued", "down", 20), action(20, 3, "down"),
        "release=foreground-lost source=3 keys=0 buttons=1",
        mark("received", "up", 21), action(21, 3, "up", 0),
        action(22, 3, "blur"), action(23, 9, "followFocus"),
        action(24, 9, "key"), "release=target-destroyed source=9 keys=1 buttons=0",
        action(25, 9, "key", 0), action(26, 3, "followFocus")
    ])


class MenuEvidence(unittest.TestCase):
    def test_round_trip(self):
        self.assertEqual(check(menu(), 1, 1),
                         dict(menus=1, owners=1, modified=1, released=2))

    def test_between_menus(self):
        second = menu().replace("source=9", "source=10").replace("target=9", "target=10")
        second = second.replace("op=2", "op=3").replace("gesture=8", "gesture=9")
        bridge = "op=27 source=3 geom=2 action=key ok=1 target=3 epoch=97"
        text = "\n".join([menu(), bridge, second])
        self.assertEqual(check(text, 2, 1)["released"], 4)
        for line in ["input-version=5 paused=1", bridge.replace("ok=1", "ok=0"),
                     bridge.replace("97", "98"), bridge.replace("ok=1", "ok=0 released=1")]:
            with self.subTest(line=line), self.assertRaises(ValueError):
                check(text.replace(bridge, line), 2, 1)

    def test_incomplete_or_mismatched(self):
        text = menu()
        for old, new in [
            ("source=9", "source=3"), ("target=9", "target=4"),
            ("op=26 source=3", "op=26 source=4"), ("op=25", "op=24"),
            ("keys=0 buttons=1", "keys=0 buttons=0"),
            ("keys=1 buttons=0", "keys=1 buttons=1"),
            ("release=foreground-lost", "release=local-priority"),
            (" released=1", ""), ("op=24", "input-version=5 paused=1\nop=24"),
            ("op=24", "op=27"), ("geom=2", "geom=1"),
            ("epoch=97", "epoch=99"), ("gesture=8 op=21", "gesture=7 op=21"),
            ("action=key", "action=text"), ("queued", "caption"),
            ("action=followFocus", "action=activate")
        ]:
            with self.subTest(old=old, new=new):
                self.assertIn(old, text)
                with self.assertRaises((ValueError, KeyError)):
                    check(text.replace(old, new, 1), 1, 1)
        for count, owners in [(0, 0), (2, 1), (1, 2)]:
            with self.assertRaises(ValueError):
                check(text, count, owners)
