import unittest

from check_trusted_live import continuity, verify


def example(idle):
    """Small fixture using the same three independent log formats as the live run."""
    mac, pc, probe = [], [], []
    tick = 1000

    def action(name, ok=True):
        nonlocal op
        op += 1
        source = 0 if name == "mode" else 9
        pc.append(f"op={op} source={source} geom=1 action={name} ok={int(ok)} "
                  f"target={source if ok else 0} epoch=19")
        mac.append(f'op {op} "{name}" {str(ok).lower()} source {source}')

    def mark(key):
        nonlocal tick
        action("text")
        probe.append(f"window=A marker={key} foreground=1 shift=0 tick={tick}")
        tick += 40

    for i in range(12):
        op = 0
        watch = i <= 10 and i % 4 in (2, 3)
        mac.append(f'ICE "host/udp A:{100+i} -> B:{200+i}"')
        pc.extend([f"ICE host/udp B:{200+i} -> A:{100+i}",
                   "peer=verified", f"grants={3 if watch else 15}", "consent=approved"])
        if i:
            mode = "standard" if not i % 2 or i == 11 else "desktop"
            mac.append(f'quick-session {i} "{mode}" watch {str(watch).lower()} signed-beacon true '
                       'route "host/udp" open-ms 99 first-layer-ms 660 connected true displayed true')
        else:
            mac += ["test PAIR example", 'live-pair reverse false direct true days 7 route "host/udp"']
        if watch:
            action("text", False)
            action("mode")
        if i == 10:
            mac.append("quick-complete 10")
        if i < 11:
            pc.append("stop=viewer-quit")
    pc += ["input-version=2 paused=1 manual=0 link=1", "input-version=3 paused=0 manual=0 link=0"]
    mac += ["viewer input waiting for link true", "viewer input waiting for link false",
            "heartbeat-recovery hold-ms 1902 return-ms 321 generations 1 3 stale-input-blocked true"]
    initial = True
    for profile in ("balanced", "balanced", "smooth"):
        mac.append(f'compare-profile "{profile}"')
        for mode in ("single", "desktop", "multi", "desktop"):
            if not initial:
                action("mode")
            if mode == "desktop":
                action("down")
                action("up")
            else:
                action("activate")
            active = 2 if mode == "multi" else 1
            mac.append(f'compare-start "{mode}" "host/udp" canvas 1920 1080 '
                       'rtp QVariant(qlonglong, 1920) QVariant(qlonglong, 1080) '
                       f'"video/H264" "MediaFoundation" "VideoToolbox" active {active} expected {active} target 30')
            if initial and idle:
                mark("S")
                tick += idle * 1000
                mac += [f"idle-still-start {idle} track 5",
                        f"idle-still-finish {idle*1000} max-probe-gap 1902 timeouts 0",
                        "idle-still-first-ms 56 ack-ms 6"]
            for n in range(-4, 2):
                mark("L")
                mac.append(f'compare "{mode}" {n} layer {60+n} ack 6 dispatch 50')
            mac.append(f'compare-summary "{mode}" 2 p50 60 p95 61 max 61')
            mark("W")
            for n in (1, 2, 3):
                action("wheel")
                probe.append(f"wheel={n} delta=-120 tick={tick}")
                tick += 10
                if n != 2:
                    mac.append(f'wheel-layer "{mode}" {n} latency 44 sent {10*n} layer {10*n+44}')
            mac.append(f'wheel-summary "{mode}" events 3 hz 100 frames 2 fps 50 unreadable 0 '
                       'repeated 0 p50 44 p95 44 max 44')
            mark("V")
            initial = False
    mac.append("PASS   : ViewerTests::liveTrusted()")
    pc.append("stop=viewer-quit")
    probe += ["destroyed=A", "destroyed=B"]
    return ["\n".join(lines) for lines in (mac, pc, probe)]


class TrustedLiveTest(unittest.TestCase):
    def test_continuity(self):
        mac, pc, probe = [], [], []
        for n in range(2):
            mac.append(f'ICE "host/udp A:40{n} -> B:50{n}"')
            pc += [f"ICE host/udp B:50{n} -> A:40{n}", "peer=verified",
                   "grants=15", "consent=approved"]
            if not n:
                mac += ["test PAIR example", 'live-pair reverse false direct true days 7 route "host/udp"',
                        "quick-complete 0"]
                pc.append("stop=viewer-quit")
        mac += ['quick-session 1 "standard" watch false signed-beacon true route "host/udp" '
                'open-ms 100 first-layer-ms 600 connected true displayed true',
                'compare-start "single" "host/udp" canvas 2560 1440 active 1 expected 1',
                "observe-start 10 utc 3000 source 9 version 1"]
        for i in range(11):
            accepted = i != 6
            key = "text" if i else "activate"
            mac.append(f'op {i+1} "{key}" {str(accepted).lower()} source 9')
            pc.append(f"op={i+1} source=9 geom=2 action={key} ok={int(accepted)} "
                      f"target={9 if accepted else 0} epoch=17")
            if i:
                mac.append(f"observe-mark {i} at {1000*i-999} op {i+1} "
                           f"accepted {str(accepted).lower()} ack 10 layer {54 if accepted else -1} "
                           f"version {1 if i <= 6 else 3}")
                if accepted:
                    probe.append(f"window=A marker=L foreground=1 shift=0 tick={i*1000}")
        mac += ["observe-end 10004 utc 13004 sent 10 completed 9 version 3 misses 1 "
                "recoveries 1 max-hold-ms 42 gap-ms 1700", "PASS   : ViewerTests::liveTrusted()"]
        pc.append("stop=viewer-quit")
        probe += ["destroyed=A", "destroyed=B"]
        logs = ["\n".join(lines) for lines in (mac, pc, probe)]
        result = continuity(*logs, 10)
        self.assertEqual(result["refused"], 1)
        self.assertEqual(result["layer_p95_ms"], 54)
        for index, before, after in [
            (0, "recoveries 1", "recoveries 0"), (1, "epoch=17", "epoch=19"),
            (2, "window=A", "window=B"), (0, "op 7 accepted false", "op 7 accepted true"),
            (0, "at 1001", "at 1000"), (0, "layer -1", "layer 24"),
            (0, "version 3", "version 4"), (1, "A:401", "A:403"),
            (1, "op=10 ", "op=9 "), (0, "at 1 op 2", "at 1 op 12"),
            (2, "destroyed=A", "window=A marker=L foreground=1 shift=0 tick=11000\ndestroyed=A")
        ]:
            broken = logs.copy()
            self.assertIn(before, broken[index])
            broken[index] = broken[index].replace(before, after, 1)
            with self.subTest(before=before), self.assertRaises(ValueError):
                continuity(*broken, 10)

    def test_reconcile(self):
        for idle in (0, 90):
            data = verify(*example(idle), idle=idle, samples=2, wheels=3)
            self.assertEqual((len(data["groups"]), data["samples"], data["wheels"]), (12, 24, 36))
            self.assertEqual(data["markers"], 96 + int(bool(idle)))
            self.assertEqual(data.get("first_response_ms"), 56 if idle else None)

    def test_inconsistent_evidence(self):
        for index, before, after in [
            (0, "signed-beacon true", "signed-beacon false"),
            (0, "first-layer-ms 660", "first-layer-ms 20"),
            (0, "timeouts 0", "timeouts 1"),
            (0, "idle-still-first-ms 56", "idle-still-first-ms 80"),
            (0, "p50 60", "p50 10"), (0, "fps 50", "fps 100"),
            (0, 'wheel-layer "single" 3', 'wheel-layer "single" 1'),
            (0, "active 2 expected 2", "active 1 expected 2"),
            (0, "QVariant(qlonglong, 1080)", "QVariant(qlonglong, 720)"),
            (0, "MediaFoundation", "software"),
            (1, "B:201", "B:202"), (1, "grants=3", "grants=15"),
            (1, "action=text ok=0", "action=text ok=1"),
            (1, "target=9", "target=3"), (1, "action=wheel", "action=other"),
            (1, "stop=viewer-quit", "stop=error"),
            (2, "marker=S", "marker=L"), (2, "foreground=1", "foreground=0"),
            (2, "tick=91040", "tick=1040"), (2, "delta=-120", "delta=120"),
            (2, "wheel=2", "wheel=3"), (2, "destroyed=B", ""),
        ]:
            with self.subTest(before=before):
                logs = example(90)
                self.assertIn(before, logs[index])
                logs[index] = logs[index].replace(before, after, 1)
                with self.assertRaises(ValueError):
                    verify(*logs, idle=90, samples=2, wheels=3)
