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


def interactive(desktop=False):
    client, host = example()
    select, respond = ("down", "up") if desktop else ("activate", "text")
    target = 0 if desktop else 8
    client = client.replace("live-pair", "return-sample 1234567\nlive-pair")
    if desktop:
        client = client.replace('"standard"', '"desktop"')
    client = client.replace("PASS   :", f"""op 25 "text" false source 8 target 0 gesture 0 reason "select-after-return"
op 28 "{select}" true source 8 target {target} gesture 0 reason ""
op 29 "{respond}" true source 8 target 0 gesture 0 reason ""
desk-feedback 0 blocked 25 selected 28 feedback 29 layer-ms 195 track 7 paint 0 1
PASS   :""")
    host = host.replace("desktop=resumed", f"""source=8 track=7 geometry=2 rect=0,0,2560,1440 dpi=96
desktop=resumed
input-version=6 paused=0 manual=0 link=0 activity=unknown-pointer-absolute
op=25 source=8 geom=2 action=text ok=0 target=0 epoch=102 reason=select-after-return
op=28 source=8 geom=2 action={select} ok=1 target=8 epoch=102
op=29 source=8 geom=2 action={respond} ok=1 target=8 epoch=102""")
    if desktop:
        host = host.replace("op=28 ", "activation=desktop-return confirmed=1 op=28\nop=28 ")
    marker = "CLICK" if desktop else "L"
    return client, host, f"""return-sample=1234567
opened=A rect=0,0,2560,1440 dpi=96
window=A marker={marker} foreground=1 shift=0 tick=100122
destroyed=A
"""


class DesktopReturnEvidence(TestCase):
    def test_visible_response_on_both_views(self):
        for desktop in (True, False):
            client, host, probe = interactive(desktop)
            views = ["desktop" if desktop else "standard"]
            result = verify(client, host, views, probe)
            self.assertEqual(result["returns"][0]["selection"], "down" if desktop else "activate")
            self.assertTrue(result["returns"][0]["blocked_before_selection"])
            self.assertNotIn("1234567", str(result))
            with self.assertRaises(ValueError):
                verify(client, host, views)

    def test_first_press_needs_target_confirmation(self):
        client, host, probe = interactive(True)
        event = "activation=desktop-return confirmed=1 op=28\n"
        self.assertIn(event, host)
        without = host.replace(event, "")
        for trial in (without, host.replace("confirmed=1", "confirmed=0"),
                      host.replace(event, event * 2), host.replace(event, event.replace("28", "29")),
                      without.replace("op=29 ", event + "op=29 "),
                      without.replace("op=25 ", event + "op=25 ")):
            with self.assertRaises(ValueError):
                verify(client, trial, ["desktop"], probe)

    def test_stale_or_foreign_input(self):
        client, host, probe = interactive()
        for part, old, new in [
            (0, "paint 0 1", "paint 1 1"), (0, "layer-ms 195", "layer-ms 0"),
            (0, "selected 28", "selected 32"), (0, "select-after-return", "invalid"),
            (0, "return-sample 1234567", "return-sample 1234568"),
            (0, 'op 29 "text"', 'op 21 "text"'),
            (1, "op=28 source=8", "op=28 source=9"), (1, "paused=0", "paused=1"),
            (1, "target=8", "target=1"), (1, "epoch=102", "epoch=101"),
            (1, "input-version=6", "input-version=5"), (1, "track=7", "track=6"),
            (1, "select-after-return", "no-permission"), (1, "geom=2 action=activate", "geom=1 action=activate"),
            (1, "op=28", "op=26 source=8 geom=2 action=key ok=1 target=8 epoch=102\nop=28"),
            (2, "marker=L", "marker=CLICK"), (2, "window=A", "window=B"),
            (2, "foreground=1", "foreground=0"), (2, "shift=0", "shift=1"),
            (2, "destroyed=A", "window=A marker=L foreground=1 shift=0 tick=101235\ndestroyed=A"),
            (2, "destroyed=A", ""),
        ]:
            with self.subTest(old=old, new=new):
                logs = [client, host, probe]
                self.assertIn(old, logs[part])
                logs[part] = logs[part].replace(old, new)
                with self.assertRaises(ValueError):
                    verify(logs[0], logs[1], ["standard"], logs[2])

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
