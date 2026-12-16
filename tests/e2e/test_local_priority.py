"""The logs must distinguish a stationary pointer, local click and explicit hold."""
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
