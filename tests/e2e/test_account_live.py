import unittest

from check_account_live import verify


def example(relay, rounds=10):
    route = "relay/tcp" if relay else "host/udp"
    mac, host, marks = ["test PAIR fixture"], [], []
    for i in range(rounds + 1):
        watch, fusion = i % 4 in (2, 3), not i % 2
        kind = "standard" if fusion else "desktop"
        mac.extend([f'ICE "{route} a:{100+i} -> b:{200+i}"',
                    f'live-account {i} {kind} watch {str(watch).lower()} '
                    f'open-ms 123 first-layer-ms 456 route "{route}"'])
        host.extend([f"ICE {route} b:{200+i} -> a:{100+i}", "peer=verified",
                     f"grants={3 if watch else 15}", "consent=approved"])
        if watch:
            mac.extend(['op 1 "text" false', 'op 2 "mode" true'])
            host.extend(["op=1 source=4 action=text ok=0 target=0",
                         "op=2 source=0 action=mode ok=1"])
        elif fusion:
            for op in range(13 if not i and relay else 1):
                host.append(f"op={op+1} source=4 action=text ok=1 target=4")
                mac.append(f'op {op+1} "text" true')
                marks.append(f"window=A marker=L foreground=1 shift=0 tick={len(marks)+5}")
        if not i and relay:
            mac.append("live-catalog 50 icons 40")
        mac.append(f"live-pulse {i} max-gap-ms 500 timeouts 0 recovered 0")
        host.append("stop=viewer-quit")
    mac.append("PASS   : ViewerTests::liveAccount()")
    marks.append("destroyed=A")
    return ["\n".join(rows) for rows in (mac, host, marks)]


class LiveEvidenceTest(unittest.TestCase):
    def test_external_udp_and_variable_length(self):
        logs = [s.replace("relay/tcp", "relay/udp") for s in example(True, 20)]
        logs[0] = logs[0].replace('ICE "', 'ICE "relay/tcp a:900 -> b:901"\nICE "', 1)
        stats = verify(*logs, True, rounds=20, udp=True)
        self.assertEqual((stats["watch_denied"], stats["sessions_with_route_change"]), (10, 1))
        self.assertEqual(stats["first_layer_p95_ms"], 456)
        with self.assertRaises(ValueError):
            verify(*logs, True, udp=True)
        logs[0] = logs[0].replace("relay/tcp", "host/udp", 1)
        with self.assertRaises(ValueError):
            verify(*logs, True, rounds=20, udp=True)

    def test_matches_independent_sessions(self):
        for relay in (True, False):
            summary = verify(*example(relay), relay)
            self.assertEqual(summary["markers"], 15 if relay else 3)
            self.assertEqual(summary["watch_denied"], 5)
            self.assertNotIn("a:100", str(summary))

    def test_missing_and_unsafe_evidence(self):
        for index, old, new in [
            (0, "live-pulse 4", "live-pulse 3"), (0, "live-catalog", "missing"),
            (0, 'op 1 "text" false', 'op 1 "text" true'),
            (0, "timeouts 0", "timeouts 1"), (0, " PAIR ", " WRONG "),
            (1, "op=2 source=4", "op=1 source=4"),
            (1, "b:201", "b:200"), (1, "grants=3", "grants=15"),
            (1, "stop=viewer-quit", "stop=peer-closed"),
            (1, "action=text ok=0", "action=text ok=1"),
            (1, "action=mode ok=1", "action=mode ok=0"),
            (1, "relay/tcp", "host/udp"),
            (2, "window=A", "window=B"), (2, "foreground=1", "foreground=0")
        ]:
            with self.subTest(index=index, change=old):
                logs = example(True)
                self.assertIn(old, logs[index])
                logs[index] = logs[index].replace(old, new, 1)
                with self.assertRaises(ValueError):
                    verify(*logs, relay=True)
