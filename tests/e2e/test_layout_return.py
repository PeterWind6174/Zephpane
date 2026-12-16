"""Keep a desktop interruption distinct from an ordinary transport loss."""
import unittest

from check_trial import check


def interrupted():
    mac, host = [], []
    for i, rights in enumerate((65551, 15)):
        if i:
            mac.append("layout-return signed-beacon 200")
            host.append("layout=delayed-recovery ok=1")
        mac.append(f'ICE "host/udp A:{i + 1} -> B:{i + 3}"')
        host.extend([f"ICE host/udp B:{i + 3} -> A:{i + 1}", "peer=verified",
                     "consent=pending", f"grants={rights}", "consent=approved"])
        if not i:
            host.append("layout=panel active=1 excluded=1")
        else:
            mac.append("desktop-switch-restored standard 15 dpi 96")
        actions = [("layout", 0)]
        if not i:
            actions.extend([("layout", 1), ("text", 0)])
        actions.extend([("down", 1), ("up", 1), ("text", 1)])
        for n, (action, ok) in enumerate(actions, 1):
            mac.append(f'op {n} "{action}" {str(bool(ok)).lower()} source 5 target 0')
            host.append(f"op={n} source=5 geom=2 action={action} ok={ok} target={5 if ok else 0}")
        if not i:
            mac.extend(["await-desktop-switch hd", "desktop-switch-closed hd"])
            host.append("stop=desktop-unavailable")
    mac.extend(["layout-return restored-before-share 1500", "PASS   : ViewerTests::livePreparation()",
                "Totals: 3 passed, 0 failed, 0 skipped"])
    host.append("stop=viewer-quit")
    probe = """opened=A rect=10,10,110,110 dpi=96
observed=A rect=10,10,110,110 dpi=96
observed=A rect=200,100,350,250 dpi=144
window=A marker=A2 foreground=1 shift=0
observed=A rect=10,10,110,110 dpi=96
window=A marker=RET foreground=1 shift=0
destroyed=A
"""
    return "\n".join(mac), "\n".join(host), probe


class LayoutReturn(unittest.TestCase):
    def test_single_use_does_not_count_as_a_quick_rejoin(self):
        first, host, probe = interrupted()
        left, right = first.split("layout-return signed-beacon 200")
        mac = ("check PAIR A\n" + left.replace("await-desktop-switch hd",
                                              "layout-single-use hd\nawait-desktop-switch hd") +
               "layout-return reapprove\ncheck PAIR B\nlayout-single-use standard" +
               right.replace("restored-before-share 1500", "restored-before-share 45000"))
        data = mac, host, probe
        result = check(*data, "layout-return", desktop_switch=True, reapprove=True)
        self.assertEqual(result["single_use_approvals"], 2)
        self.assertEqual(result["including_approval_ms"], 45000)
        self.assertNotIn("rejoin_ms", result)
        with self.assertRaises(ValueError):
            check(*data, "layout-return", desktop_switch=True)
        with self.assertRaises(ValueError):
            check(*data, "layout-return", reapprove=True)
        for which, old, new in [
                (0, " PAIR B", " quick"),
                (0, "layout-single-use hd", "layout-single-use standard"),
                (0, "layout-return reapprove", "layout-return signed-beacon"),
                (0, "45000", "140001"),
                (1, "consent=pending", "consent=denied"),
                (1, "consent=approved", "consent=approved\nconsent=pending")]:
            logs = list(data)
            with self.subTest(old=old):
                self.assertIn(old, logs[which])
                logs[which] = logs[which].replace(old, new, 1)
                with self.assertRaises(ValueError):
                    check(*logs, "layout-return", desktop_switch=True, reapprove=True)

    def test_interruption_removes_single_use_permission(self):
        data = interrupted()
        result = check(*data, "layout-return", desktop_switch=True)
        self.assertTrue(result["desktop_switch"] and result["layout_restored"])
        self.assertEqual(result["input_markers"], 2)
        with self.assertRaises(ValueError):
            check(*data, "layout-return")
        with self.assertRaises(ValueError):
            check(*data, "layout", desktop_switch=True)
        for which, old, new in [
                (0, "await-desktop-switch hd", "layout-test abrupt transport loss"),
                (0, "desktop-switch-closed hd", "still waiting"),
                (0, "standard 15 dpi 96", "standard 65551 dpi 96"),
                (1, "stop=desktop-unavailable", "stop=peer-closed"),
                (1, "stop=desktop-unavailable", "desktop=waiting\nstop=desktop-unavailable"),
                (1, "layout=delayed-recovery ok=1", "layout=delayed-recovery ok=0"),
                (1, "grants=15", "grants=65551"),
                (1, "grants=15", "source=17\ngrants=15"),
                (2, "dpi=144", "dpi=96"),
                (2, "marker=RET", "marker=BAD"),
                (2, "dpi=96\nwindow=A marker=RET", "dpi=144\nwindow=A marker=RET")]:
            logs = list(data)
            with self.subTest(old=old, new=new):
                self.assertIn(old, logs[which])
                logs[which] = logs[which].replace(old, new, 1)
                with self.assertRaises(ValueError):
                    check(*logs, "layout-return", desktop_switch=True)
