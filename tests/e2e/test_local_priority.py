"""The logs must distinguish a stationary pointer, local click and explicit hold."""
import re
import unittest

from check_trial import check


def evidence():
    mac = ['ICE "host/udp A:1 -> B:2"']
    host = ["ICE host/udp B:2 -> A:1", "consent=pending", "peer=verified",
            "grants=15", "consent=approved"]
    actions = ["down", "up", "text", "key", "text", "text", "text", "down", "up", "text"]
    for seq, action in enumerate(actions, 1):
        if seq == 5:
            host.extend(["absolute-motion cursor=moved disposition=local",
                         "release=local-priority source=5 keys=1 buttons=0",
                         "input-version=2 paused=1 manual=0 link=0 activity=unknown-pointer-absolute"])
        if seq == 6:
            host.append("input-version=3 paused=0 manual=0 link=0 activity=unknown-pointer-absolute")
            mac.append("local-handoff 1 2 3 blocked-ms 3002")
        ok = seq not in (5, 6, 7)
        mac.append(f'op {seq} "{action}" {str(ok).lower()} source 5 target 0')
        host.append(f'op={seq} source=5 geom=2 action={action} ok={int(ok)} target={5 if ok else 0}')
    mac.extend(["PASS   : ViewerTests::livePreparation()", "Totals: 3 passed, 0 failed, 0 skipped"])
    host.append("stop=viewer-quit")
    probe = """shift-state=0
down=A tick=500
window=A marker=A0 foreground=1 shift=0
shift-state=1
shift-state=0
down=A tick=2000
down=A tick=5072
window=A marker=RET foreground=1 shift=0
destroyed=A
"""
    return "\n".join(mac), "\n".join(host), probe


class LocalPriority(unittest.TestCase):
    def test_scroll_requires_a_new_click_and_exactly_one_real_wheel(self):
        def fixture(view, keys=False):
            a, b, sample = evidence()
            before = "local-view " + view + " source 5\n"
            trace = "catalog_start=desktop\nsource=5 track=1\n"
            mac, host = [], []
            if view == "fusion":
                before = 'op 1 "mode" true source 0 target 0\n' + before
                trace = ("catalog_start=desktop\nsource=1 track=1\ncatalog_start=fusion\n"
                         "source=5 track=2\nop=1 source=0 geom=0 action=mode ok=1 target=0\n")
            a = re.sub(r"op (\d+)", lambda m: f"op {int(m[1])*10}", a)
            b = re.sub(r"op=(\d+)", lambda m: f"op={int(m[1])*10}", b)
            rejected = ["wheel", "wheel", "zoom", "move"]
            if view == "fusion":
                rejected.append("followFocus")
            if keys:
                rejected.extend(["key", "key"])
            for n, action in enumerate(rejected, 71):
                mac.append(f'op {n} "{action}" false source 5 target 0 gesture 0 '
                           'reason "select-after-return"')
                host.append(f"op={n} source=5 geom=2 action={action} ok=0 target=0 "
                            "epoch=8 reason=select-after-return")
            if keys:
                mac.append(f"local-shift-pair {n-1} {n} selected false")
            a = before + a.replace("op 80 ", "local-scroll-check 3\n" + "\n".join(mac) + "\nop 80 ")
            b = trace + b.replace("op=80 ", "\n".join(host) + "\nop=80 ")
            a = a.replace("PASS   :", "local-selection 3 requested true after-rejection true cleared true\n"
                          'op 110 "wheel" true source 5 target 0\nlocal-wheel-after-selection 3\nPASS   :')
            b = b.replace("stop=", "op=110 source=5 geom=2 action=wheel ok=1 target=5\nstop=")
            sample = re.sub(r"down=A tick=(\d+)", lambda m: m[0] + f"\nup=A tick={int(m[1])+10}",
                            sample)
            wheel = "priority-wheel=A horizontal=0 delta=120 ctrl=0 foreground=1 tick=5130"
            if keys:
                a = a.replace("PASS   :", 'op 120 "key" true source 5 target 0\n'
                              'op 130 "key" true source 5 target 0\n'
                              'local-shift-pair 120 130 selected true\nPASS   :')
                b = b.replace("stop=", "op=120 source=5 geom=2 action=key ok=1 target=5\n"
                              "op=130 source=5 geom=2 action=key ok=1 target=5\nstop=")
                sample = sample.replace("shift-state=1\nshift-state=0",
                                        "shift-state=1\nmodifier=A held=1 tick=600\n"
                                        "modifier=A held=0 tick=1990\nshift-state=0")
                wheel += ("\nmodifier=A held=1 tick=5200\nshift-state=1\n"
                          "modifier=A held=0 tick=5400\nshift-state=0")
            return (a, b, "priority-scroll=armed\n" +
                    sample.replace("destroyed=A", wheel + "\ndestroyed=A"))

        for view in ("desktop", "fusion"):
            logs = fixture(view)
            def verify(rows):
                return check(*rows, "priority-auto", priority_view=view, handback=True,
                             priority_scroll=True)
            result = verify(logs)
            self.assertEqual(result["blocked_pointer_ops"], 4 + int(view == "fusion"))
            self.assertEqual(result["received_after_selection"], 1)
            with self.assertRaises(ValueError):
                check(*logs, "priority-auto", priority_view=view, handback=True)
            for i, previous, change in (
                    (0, "local-scroll-check 3", "local-scroll-check 2"),
                    (0, "local-wheel-after-selection 3", ""),
                    (0, "select-after-return", "other"),
                    (1, "select-after-return", "wrong-source"),
                    (2, "wheel=A", "wheel=B"), (2, "tick=5130", "tick=90"),
                    (2, "ctrl=0", "ctrl=1"), (2, "delta=120", "delta=-120"),
                    (2, "priority-wheel=A", "priority-wheel=A\npriority-wheel=A")):
                invalid = list(logs)
                self.assertIn(previous, invalid[i])
                invalid[i] = invalid[i].replace(previous, change, 1)
                with self.subTest(view=view, change=change), self.assertRaises(ValueError):
                    verify(invalid)
            def verify_pairs(rows):
                return check(*rows, "priority-auto", priority_view=view, handback=True,
                             priority_scroll=True, priority_keys=True)
            paired = fixture(view, keys=True)
            result = verify_pairs(paired)
            self.assertEqual((result["blocked_key_ops"], result["restored_key_edges"]), (2, 2))
            self.assertEqual(result["rejected"], 9 + int(view == "fusion"))
            with self.assertRaises(ValueError):
                verify(paired)
            with self.assertRaises(ValueError):
                verify_pairs(logs)
            for i, previous, change in (
                    (0, "selected false", "selected true"),
                    (0, "120 130 selected", "130 120 selected"),
                    (1, "action=key ok=0", "action=key ok=1"),
                    (1, "action=key ok=0 target=0 epoch=8 reason=select-after-return",
                     "action=key ok=0 target=0 epoch=8 reason=other"),
                    (2, "modifier=A held=0 tick=5400", ""),
                    (2, "modifier=A held=1 tick=5200", "modifier=B held=1 tick=5200"),
                    (2, "tick=1990", "tick=5080"),
                    (2, "tick=5200", "tick=5120"),
                    (2, "tick=5400", "tick=5000"),
                    (2, "shift-state=1", "shift-state=1\nshift-state=0\nshift-state=1"),
                    (2, "down=A tick=5072", "modifier=A held=1 tick=5050\ndown=A tick=5072")):
                invalid = list(paired)
                self.assertIn(previous, invalid[i])
                invalid[i] = invalid[i].replace(previous, change, 1)
                with self.subTest(view=view, change=change), self.assertRaises(ValueError):
                    verify_pairs(invalid)

    def test_priority_view_is_bound_to_the_sole_input_recipient(self):
        mac, host, probe = evidence()
        prefix = "local-view desktop source 5\n"
        trace = "catalog_start=desktop\nsource=5 track=1\n" + host
        result = check(prefix + mac, trace, probe, "priority-auto", priority_view="desktop")
        self.assertEqual(result["view"], "desktop")
        for bad in (mac, mac + "\n" + prefix, prefix * 2 + mac,
                    prefix.replace("5", "4") + mac, prefix.replace("desktop", "fusion") + mac):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                check(bad, trace, probe, "priority-auto", priority_view="desktop")

    def test_fusion_accounts_for_mode_and_rejected_prior_visibility(self):
        mac, host, probe = evidence()
        mac = re.sub(r"op (\d+)", lambda m: f"op {int(m[1])+2}", mac)
        host = re.sub(r"op=(\d+)", lambda m: f"op={int(m[1])+2}", host)
        setup = 'op 1 "mode" true source 0 target 0\n'
        extra = 'op 2 "visibility" false source 1 target 0\n'
        prefix = "local-view fusion source 5\n"
        trace = ("catalog_start=desktop\nsource=1 track=1\n"
                 "catalog_start=fusion\nsource=5 track=2\n"
                 "op=1 source=0 geom=0 action=mode ok=1 target=0\n")
        stale = "op=2 source=1 geom=2 action=visibility ok=0 target=0\n"

        def verify(left, right):
            return check(left, right, probe, "priority-auto", priority_view="fusion")

        self.assertEqual(verify(setup + prefix + mac, trace + host)["setup_operations"], 1)
        left, right = setup + extra + prefix + mac, trace + stale + host
        self.assertEqual(verify(left, right)["input_operations"], 10)
        for a, b in (
            (left.replace("false source 1", "true source 1"), right.replace("visibility ok=0", "visibility ok=1")),
            (left.replace("visibility", "key"), right.replace("visibility", "key")),
            (left, right.replace("catalog_start=fusion", "catalog_start=desktop")),
            (left, right.replace("source=1 track=", "source=3 track=")),
            (left, right.replace("source=5 track=", "source=6 track=")),
            (prefix + setup + extra + mac, right),
            (prefix + mac, trace.split("op=1")[0] + host),
            (left.replace("source 5", "source 6", 1), right.replace("source=5 geom", "source=6 geom", 1)),
        ):
            with self.subTest(a=a, b=b), self.assertRaises(ValueError):
                verify(a, b)

    def test_click_hint_clears_only_after_a_new_selection(self):
        mac, host, probe = evidence()
        proof = "local-selection 3 requested true after-rejection true cleared true\n"
        current = mac.replace("PASS   :", proof + "PASS   :")
        self.assertTrue(check(current, host, probe, "priority-auto",
                              handback=True)["selection_verified"])
        self.assertNotIn("selection_verified", check(mac, host, probe, "priority-auto"))
        for invalid in (mac, proof + mac, mac + "\n" + proof, proof + current,
                        current.replace("selection 3", "selection 2"),
                        current.replace("requested true", "requested false"),
                        current.replace("after-rejection true", "after-rejection false"),
                        current.replace("cleared true", "cleared false")):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                check(invalid, host, probe, "priority-auto", handback=True)

    def test_independent_key_up_starts_a_new_quiet_period(self):
        mac, host, probe = evidence()
        mac = "local-key-fixture\n" + "\n".join(
            line for line in mac.splitlines() if not line.startswith('op 4 '))
        host = "\n".join(line for line in host.splitlines()
                         if not line.startswith(("op=4 ", "absolute-motion ")))
        host = host.replace("unknown-pointer-absolute", "unknown-keyboard").replace("keys=1", "keys=0")
        probe = (probe.replace("tick=500\n", "tick=500\nup=A tick=551\n")
                 .replace("down=A tick=2000", "modifier=A held=1 tick=2000\nmodifier=A held=0 tick=2050")
                 .replace("tick=5072\n", "tick=5072\nup=A tick=5090\n"))
        result = check(mac, host, probe, "priority-key")
        self.assertEqual((result["held_ms"], result["after_release_ms"]), (50, 3022))
        mac = mac.replace("blocked-ms 3002", "blocked-ms 7500")
        host = host.replace("input-version=3", "local-hold=extended tick_ms=5015\ninput-version=3")
        probe = probe.replace("tick=2050", "tick=6500").replace(
            "tick=5072", "tick=9560").replace("tick=5090", "tick=9570")
        result = check(mac, host, probe, "priority-key-hold")
        self.assertEqual((result["held_ms"], result["after_release_ms"], result["extended"]),
                         (4500, 3060, 1))
        for i, old, new in [(0, "local-key-fixture", "other"), (0, "7500", "4300"),
                            (1, "unknown-keyboard", "pointer"), (1, "keys=0", "keys=1"),
                            (1, "5015", "7400"), (2, "modifier=A held=0", "modifier=B held=0"),
                            (2, "modifier=A held=1", "modifier=A held=0"),
                            (2, "tick=9560", "tick=7200")]:
            logs = [mac, host, probe]
            logs[i] = logs[i].replace(old, new)
            with self.subTest(old=old), self.assertRaises(ValueError):
                check(*logs, "priority-key-hold")

    def test_click_measures_quiet_period_from_release(self):
        mac, host, probe = evidence()
        for start, end in [(500, 501), (2000, 2030), (5072, 5072)]:
            probe = probe.replace(f"down=A tick={start}\n",
                                  f"down=A tick={start}\nup=A tick={end}\n")
        result = check(mac, host, probe, "priority-auto")
        self.assertEqual((result["held_ms"], result["after_release_ms"]), (30, 3042))
        for replacement in ("", "up=B tick=2030", "up=A tick=1999", "up=A tick=2300"):
            with self.assertRaises(ValueError):
                check(mac, host, probe.replace("up=A tick=2030", replacement), "priority-auto")

    def test_stationary_button_held_across_quiet_period(self):
        mac, host, probe = evidence()
        mac = mac.replace("blocked-ms 3002", "blocked-ms 7500")
        host = host.replace("input-version=3", "local-hold=extended tick_ms=5015\ninput-version=3")
        probe = probe.replace("tick=500\n", "tick=500\nup=A tick=520\n").replace(
            "down=A tick=5072", "up=A tick=6500\ndown=A tick=9560\nup=A tick=9570")
        result = check(mac, host, probe, "priority-hold")
        self.assertEqual((result["held_ms"], result["after_release_ms"], result["extended"]),
                         (4500, 3060, 1))
        with self.assertRaises(ValueError):
            check(mac, host, probe, "priority-auto")
        for which, old, new in [
                (0, "7500", "3000"), (1, "5015", "2240"), (1, "5015", "6501"),
                (1, "local-hold=", "other="), (2, "up=A tick=6500", "up=B tick=6500"),
                (2, "tick=6500", "tick=5050"), (2, "tick=9560", "tick=7000"),
                (2, "tick=9570", "tick=9560\nup=A tick=9600")]:
            logs = [mac, host, probe]
            with self.subTest(old=old, new=new):
                logs[which] = logs[which].replace(old, new, 1)
                with self.assertRaises(ValueError):
                    check(*logs, "priority-hold")

    def test_takeover_and_old_operations(self):
        mac, host, probe = evidence()
        result = check(mac, host, probe, "priority-auto")
        self.assertEqual((result["rejected"], result["blocked_ms"],
                          result["local_to_next_click_ms"]), (3, 3002, 3072))
        with self.assertRaises(ValueError):
            check(mac, host, probe, "priority")
        for script, original, substitute in [
                (0, "blocked-ms 3002", "blocked-ms 150"),
                (0, "1 2 3", "1 2 2"),
                (1, "keys=1", "keys=0"),
                (1, "manual=0", "manual=1"),
                (1, "link=0", "link=1"),
                (1, "cursor=moved", "cursor=same"),
                (1, "grants=15", "grants=31"),
                (1, "target=5", "target=2"),
                (1, "ok=0 target=0", "ok=0 target=5"),
                (2, "down=A tick=2000", ""),
                (2, "tick=5072", "tick=2240"),
                (2, "marker=RET", "marker=BAD"),
                (2, "shift-state=0\ndown=A tick=2000", "down=A tick=2000")]:
            logs = [mac, host, probe]
            with self.subTest(original=original, substitute=substitute):
                logs[script] = logs[script].replace(original, substitute, 1)
                with self.assertRaises(ValueError):
                    check(*logs, "priority-auto")
