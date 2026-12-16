"""A successful remote activation alone cannot verify a Mac key window."""
import unittest

from check_trial import check


def evidence():
    mac = ['ICE "host/udp A:1 -> B:2"', "decoded 11 520 320 mapped true",
           "decoded 12 840 510 mapped true"]
    host = ["ICE host/udp B:2 -> A:1", "consent=pending", "peer=verified",
            "grants=15", "consent=approved", "source=1 track=11 geometry=1 dpi=96",
            "source=2 track=12 geometry=1 dpi=144"]

    def op(seq, window, action):
        target = window if action == "activate" else 0
        mac.append(f'op {seq} "{action}" true source {window} target {target} gesture 0')
        host.append(f'op={seq} source={window} geom=1 action={action} ok=1 target={window}')

    for n, window in enumerate((1, 2, 1)):
        if n:
            mac.append(f"dock-select {window}/2 id {window}")
        seq = 2 * n + 1
        op(seq, window, "activate")
        if not n:
            mac.extend(["dock-qualified 1 2", "dock-primary 1"])
        mac.append(f"dock-key {window} op {seq} track {10+window} other {13-window} levels 3 2")
        if not n:
            mac.append("dock-driver appkit")
            continue
        mark = "A2" if window == 1 else "B2"
        mac.append(f'marker "{mark}" op {seq+1} expect true')
        op(seq + 1, window, "text")
        mac.append(f"dock-confirmed {window}")
    mac.extend(["PASS   : ViewerTests::livePreparation()", "Totals: 3 passed, 0 failed, 0 skipped"])
    host.append("stop=viewer-quit")
    probe = ("window=B marker=B2 foreground=1 shift=0\n"
             "window=A marker=A2 foreground=1 shift=0\ndestroyed=A\ndestroyed=B\n")
    return "\n".join(mac), "\n".join(host), probe


class DockEvidence(unittest.TestCase):
    def test_tracks_and_recipients(self):
        mac, host, probe = evidence()
        result = check(mac, host, probe, "dock-keys")
        self.assertEqual((result["dock_key_transitions"], result["driver"]), (3, "appkit"))
        self.assertEqual(result["mac_key_observed"], 3)
        both = mac + "\nconfirmed_activation op=1 id=1 key=1 active=1"
        self.assertEqual(check(both, host, probe, "dock-keys")["mac_key_observed"], 3)
        for slot, original, change in [
                (0, "dock-key 2", "dock-key 1"),
                (0, "op 3 track", "op 1 track"),
                (0, "other 11", "other 12"),
                (0, "levels 3 2", "levels 3 3"),
                (0, "levels 3 2", "levels 2 1"),
                (0, "dock-primary 1", "dock-primary 2"),
                (0, "decoded 11", "decoded 15"),
                (0, 'marker "B2" op 4', 'marker "B2" op 6'),
                (1, "track=12", "track=11"),
                (1, "action=text ok=1 target=2", "action=text ok=1 target=1"),
                (2, "window=B marker=B2", "window=A marker=A2"),
                (2, "foreground=1", "foreground=0")]:
            sample = [mac, host, probe]
            with self.subTest(original=original, change=change):
                self.assertIn(original, sample[slot])
                sample[slot] = sample[slot].replace(original, change, 1)
                with self.assertRaises(ValueError):
                    check(*sample, "dock-keys")

    def test_legacy_does_not_imply_key_observation(self):
        mac, host, probe = evidence()
        legacy = "\n".join(line for line in mac.splitlines()
                           if not line.startswith(("dock-key", "dock-primary")))
        self.assertEqual(check(legacy, host, probe, "dock")["dock_key_transitions"], 0)
        with self.assertRaises(ValueError):
            check(legacy, host, probe, "dock-keys")
