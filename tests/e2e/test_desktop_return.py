from unittest import TestCase

from check_desktop_return import verify


def example():
    client = """startup start 0
ICE "host/udp A:1 -> B:2"
live-pair reverse false direct true days 7 route "host/udp"
startup start 0
ICE "host/udp A:3 -> B:4"
quick-session 1 "standard" watch false signed-beacon true route "host/udp" open-ms 620 first-layer-ms 940 connected true displayed true
desk-await 0 "standard" epoch 100
startup desktopWait 5000
desk-parked 0 101
startup desktopReady 8300
startup desktopRequested 8500
startup desktopRestored 8560
desk-resumed 0 new-layer-ms 304 versions 1 6 route "host/udp"
PASS   : ViewerTests::liveTrusted()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 9700ms
"""
    grant = "consent=pending\npeer=verified\ngrants=15\nconsent=approved\n"
    host = ("ICE host/udp B:2 -> A:1\n" + grant + "stop=viewer-quit\n" +
            "ICE host/udp B:4 -> A:3\n" + grant +
            "desktop=waiting\ndesktop=ready\ndesktop=resumed\nstop=viewer-quit\n")
    return client, host


class DesktopReturnEvidence(TestCase):
    def test_matched_ordinary_desktop(self):
        result = verify(*example(), ["standard"])
        self.assertEqual(result["returns"], [
            dict(view="standard", first_ms=940, wait_ms=3300, verify_ms=60,
                 new_layer_ms=304, versions=[1, 6])])
        self.assertNotIn("B:4", str(result))

    def test_missing_or_contradictory_evidence(self):
        client, host = example()
        changes = [
            ("A:3", "A:8"), ("versions 1 6", "versions 1 1"),
            ("versions 1 6", "versions 1 4294967298"),
            ("displayed true", "displayed false"), ("desk-parked 0 101", "desk-parked 0 99"),
            ("desktopRequested 8500", "desktopRequested 8100"),
            ("desktopReady 8300", "desktopReady 5001"),
            ("desktopRestored 8560", "desktopRestored 9200"),
            ("desktopRequested 8500", "desktopRequested 8500\nstartup desktopRequested 8501"),
            ("signed-beacon true", "signed-beacon false"), ("3 passed", "2 passed"),
            ("watch false", "watch true"), ("grants=15", "grants=65535"),
            ("desktop=ready", "desktop=ready\nop=7 action=text"),
            ("desktop=ready", "desktop=ready\ndesktop=ready"),
            ("desktop=resumed", "desktop=ready"), ("stop=viewer-quit", "stop=desktop-timeout"),
        ]
        for old, new in changes:
            with self.subTest(change=old):
                self.assertIn(old, client + host)
                changed = ((client.replace(old, new), host) if old in client
                           else (client, host.replace(old, new)))
                with self.assertRaises(ValueError):
                    verify(*changed, ["standard"])
        with self.assertRaises(ValueError):
            verify(client, host, ["standard", "desktop"])
