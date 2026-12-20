from contextlib import redirect_stderr
from io import StringIO
import re
import unittest

from check_trusted_live import (activation_receipts, compare_block, continuity, cuts, device_page,
                                parse_args, passive_session, scroll_summary, single_smoke, single_use,
                                verify, wheel_timeline)


class PassiveObserver(unittest.TestCase):
    def logs(self, gap=True):
        mac = ['ICE "host/udp A:401 -> B:501"', "trial PAIR test", "lan-single-use approved",
               'op 11 "activate" true source 1 target 1',
               'compare-start "single" "host/udp" active 1 expected 1',
               "passive-start 12 source 1 track 8 version 1 shown 10 utc 100000"]
        host = ["ICE host/udp B:501 -> A:401", "consent=pending", "peer=verified", "grants=15",
                "consent=approved", "catalog_start=fusion required=1", "source=1 track=8 geometry=2",
                "op=11 source=1 geom=2 action=activate ok=1 target=1 epoch=77"]
        if gap:
            mac += ["viewer input waiting for link true", "passive-hold 4020 shown 22 utc 104020",
                    "viewer input waiting for link false",
                    "passive-return 5890 version 3 shown 23 click-required true",
                    "passive-layer 6000 shown 24",
                    "passive-end 12010 source 1 version 3 shown 52 holds 1 recoveries 1 "
                    "last-ms 1850 gap-ms 3200 click-required true"]
            host += ["release=link-stalled source=1 keys=0 buttons=0",
                     "input-version=2 paused=1 manual=0 link=1 activity=none",
                     "input-version=3 paused=0 manual=0 link=0 activity=none"]
        else:
            mac += ["passive-end 12008 source 1 version 1 shown 58 holds 0 recoveries 0 "
                    "last-ms 0 gap-ms 246 click-required false"]
            host += ["release=viewer-quit source=1 keys=0 buttons=0"]
        mac += ["lan-single-use closed", "PASS   : ViewerTests::liveTrusted()",
                "Totals: 3 passed, 0 failed, 0 skipped"]
        host += ["stop=viewer-quit"]
        probe = ["opened=B rect=0", "opened=A rect=1", "shift-state=0", "destroyed=A", "destroyed=B"]
        return tuple("\n".join(rows) for rows in (mac, host, probe))

    def test_quiet_period_is_not_a_recovery(self):
        logs = self.logs(False)
        self.assertEqual(passive_session(*logs, 12)["holds"], 0)
        with self.assertRaises(ValueError):
            passive_session(*logs, 12, require_gap=True)
        args = ["mac", "host", "probe", "--single-use", "--passive", "12"]
        self.assertTrue(parse_args(args + ["--require-gap"]).require_gap)
        self.assertTrue(parse_args(args + ["--require-gap", "--after-gap"]).after_gap)
        self.assertTrue(parse_args(args + ["--require-gap", "--after-gap",
                                          "--after-gap-keys"]).after_gap_keys)
        for invalid in (args + ["--reselect"], args + ["--progress"], args + ["--observe", "12"],
                        args + ["--after-gap"], args + ["--require-gap", "--after-gap-keys"],
                        args[:-1] + ["1801"], args[:3] + ["--require-gap"],
                        args[:3] + ["--passive", "12"]):
            with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                parse_args(invalid)

    def after_gap_logs(self):
        mac, pc, probe = self.logs()
        mac = mac.replace("lan-single-use closed", "\n".join([
            'op 32 "wheel" false source 1 target 0 gesture 0 reason "select-after-return"',
            'op 34 "activate" true source 1 target 1 gesture 0 reason ""',
            'op 36 "text" true source 1 target 0 gesture 0 reason ""',
            "post-gap 1 blocked 32 selected 34 feedback 36 layer-ms 75 version 3 paint 0 1",
            "lan-single-use closed"]))
        pc = pc.replace("stop=viewer-quit", "\n".join([
            "op=32 source=1 geom=2 action=wheel ok=0 target=0 epoch=77 reason=select-after-return",
            "op=34 source=1 geom=2 action=activate ok=1 target=1 epoch=77",
            "op=36 source=1 geom=2 action=text ok=1 target=1 epoch=77",
            "release=viewer-quit source=1 keys=0 buttons=0", "stop=viewer-quit"]))
        probe = probe.replace("destroyed=A", "window=A marker=L foreground=1 shift=0 tick=28000\n"
                              "destroyed=A")
        return mac, pc, probe

    def test_post_gap_is_separate_from_passive_observation(self):
        pair = self.after_gap_logs()
        result = passive_session(*pair, 12, require_gap=True, after_gap=True)
        self.assertEqual(result["commands_during_observation"], 0)
        self.assertEqual(result["post_gap"], dict(blocked=32, selected=34, feedback=36, layer_ms=75))
        for kwargs in ({}, dict(require_gap=True), dict(after_gap=True)):
            with self.assertRaises(ValueError):
                passive_session(*pair, 12, **kwargs)
        for log in (self.logs(), self.logs(False)):
            with self.assertRaises(ValueError):
                passive_session(*log, 12, require_gap=True, after_gap=True)

    def test_post_gap_keys_require_exact_refusals_and_no_modifiers_at_probe(self):
        option = dict(require_gap=True, after_gap=True, after_gap_keys=True)
        mac, pc, probe = self.after_gap_logs()
        with self.assertRaises(ValueError):
            passive_session(mac, pc, probe, 12, **option)
        mac = mac.replace("op 34 ", "op 38 ").replace("op 36 ", "op 40 ").replace(
            "selected 34 feedback 36", "selected 38 feedback 40")
        pc = pc.replace("op=34 ", "op=38 ").replace("op=36 ", "op=40 ")
        for op, action in [(33, "text"), (34, "key"), (36, "key")]:
            mac = mac.replace("op 38 ", f'op {op} "{action}" false source 1 target 0 '
                              'gesture 0 reason "select-after-return"\nop 38 ')
            pc = pc.replace("op=38 ", f"op={op} source=1 geom=2 action={action} ok=0 target=0 "
                            "epoch=77 reason=select-after-return\nop=38 ")
        record = "gap-key-check 1 text 33 shift-down 34 shift-up 36\n"
        mac = mac.replace("op 38 ", record + "op 38 ")
        passed = passive_session(mac, pc, probe, 12, **option)
        self.assertEqual(passed["commands_after_start"], 6)
        self.assertEqual(passed["commands_during_observation"], 0)
        self.assertEqual(passed["post_gap"], dict(blocked=32, blocked_text=33, blocked_shift_down=34,
                                                   blocked_shift_up=36, selected=38, feedback=40,
                                                   layer_ms=75))
        with self.assertRaises(ValueError):
            passive_session(mac, pc, probe, 12, require_gap=True, after_gap=True)
        for index, old, new in [(0, record, ""), (0, record, record * 2),
                                (0, "gap-key-check 1", "gap-key-check 2"),
                                (0, "text 33", "text 31"), (0, "shift-up 36", "shift-up 34"),
                                (0, 'op 34 "key" false', 'op 34 "key" true'),
                                (0, 'op 36 "key" false', 'op 36 "text" false'),
                                (1, "op=33 source=1", "op=33 source=2"),
                                (1, "action=key ok=0", "action=key ok=1"),
                                (1, "epoch=77 reason=select-after-return\nop=36",
                                 "epoch=77 reason=busy\nop=36"),
                                (2, "window=A", "modifier=A held=1 tick=27900\nwindow=A"),
                                (2, "shift=0", "shift=1")]:
            pair = [mac, pc, probe]
            self.assertIn(old, pair[index])
            pair[index] = pair[index].replace(old, new, 1)
            with self.subTest(old=old), self.assertRaises(ValueError):
                passive_session(*pair, 12, **option)

    def test_post_gap_rejects_wrong_refusal_wrong_target_and_extra_input(self):
        logs = self.after_gap_logs()
        for index, old, new in [
                (0, "select-after-return", "busy"), (1, "select-after-return", "busy"),
                (0, "selected 34", "selected 32"), (0, "feedback 36", "feedback 35"),
                (0, "paint 0 1", "paint 1 1"), (0, "post-gap 1", "post-gap 2"),
                (0, 'op 32 "wheel" false', 'op 32 "wheel" true'),
                (1, "geom=2 action=text", "geom=3 action=text"),
                (1, "epoch=77 reason", "epoch=78 reason"),
                (1, "op=36 source=1", "op=36 source=2"),
                (1, "activity=none", "activity=keyboard"),
                (1, "release=viewer-quit", "release=focus-lost"),
                (2, "foreground=1", "foreground=0"), (2, "window=A", "window=B"),
                (2, "marker=L", "marker=S"), (2, "shift=0", "shift=1"),
                (2, "destroyed=A", "wheel=1 delta=-120 tick=101\ndestroyed=A")]:
            pair = list(logs)
            self.assertIn(old, pair[index])
            pair[index] = pair[index].replace(old, new, 1)
            with self.subTest(old=old), self.assertRaises(ValueError):
                passive_session(*pair, 12, require_gap=True, after_gap=True)
        rows = logs[0].splitlines()
        late = next(i for i, line in enumerate(rows) if line.startswith("op 32 "))
        rows[late], rows[late-1] = rows[late-1], rows[late]
        with self.assertRaises(ValueError):
            passive_session("\n".join(rows), *logs[1:], 12, require_gap=True, after_gap=True)

    def test_recovery_requires_a_new_layer_and_no_input(self):
        mac, pc, probe = self.logs()
        result = passive_session(mac, pc, probe, 12, require_gap=True)
        self.assertEqual((result["holds"], result["return_to_layer_ms"],
                          result["waiting_for_selection_ms"]), (1, 110, 6010))
        with self.assertRaises(ValueError):
            single_use(mac, pc, probe, observe=12)
        for index, old, new in (
            (0, "shown 24", "shown 23"), (0, "layer 6000", "layer 4000"),
            (0, "layer 6000", "layer 10200"), (0, "recoveries 1", "recoveries 0"),
            (0, "click-required true", "click-required false"),
            (0, "start 12", "start 10"), (0, "end 12010", "end 11010"),
            (0, "source 1 track 8", "source 2 track 8"),
            (0, "op 11", "op 10"), (0, "hold 4020", "hold 6001"),
            (0, "waiting for link true", "waiting for link false"),
            (1, "track=8", "track=3"), (1, "link-stalled", "local-priority"),
            (1, "activity=none", "activity=pointer"), (1, "grants=15", "grants=31"),
            (1, "manual=0", "manual=1"), (1, "version=3", "version=2"),
            (1, "source=1 keys=0", "source=1 keys=1"),
            (2, "destroyed=B", "down=A tick=12500\ndestroyed=B"),
            (2, "shift-state=0", "shift-state=1"),
        ):
            rows = [mac, pc, probe]
            self.assertIn(old, rows[index])
            rows[index] = rows[index].replace(old, new, 1)
            with self.subTest(change=(index, old, new)), self.assertRaises(ValueError):
                passive_session(*rows, 12, require_gap=True)
        extra = mac.replace("passive-layer", 'op 18 "activate" true source 1 target 1\npassive-layer')
        other = pc.replace("stop=", "op=18 source=1 geom=2 action=activate ok=1 target=1 epoch=77\nstop=")
        with self.assertRaises(ValueError):
            passive_session(extra, other, probe, 12)

    def test_passive_control_events_must_be_inside_trial(self):
        mac, pc, probe = self.logs()
        up = "viewer input waiting for link false"
        outside = mac.replace(up + "\n", "").replace("lan-single-use closed",
                                                   up + "\nlan-single-use closed")
        for bad in (outside, mac.replace("gap-ms 3200", "gap-ms 0"),
                    mac.replace("active 1 expected 1", "inactive 1 expected 1"),
                    mac.replace("active 1 expected 1", "active 1 expected 10")):
            with self.assertRaises(ValueError):
                passive_session(bad, pc, probe, 12, require_gap=True)
        with self.assertRaises(ValueError):
            passive_session(mac, pc, probe + "\nunexpected-wheel window=A", 12)
        mac, pc, probe = self.logs(False)
        release = "release=viewer-quit source=1 keys=0 buttons=0"
        for invalid in (pc.replace(release + "\n", "") + "\n" + release,
                        release + "\n" + pc.replace(release + "\n", ""),
                        pc.replace("stop=", "input-version=2 paused=1 manual=1 link=0\nstop=")):
            with self.assertRaises(ValueError):
                passive_session(mac, invalid, probe, 12)


def example(idle, *, smoke=False, burst=False):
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
        if smoke and name == "activate":
            mac[-1] += f" target {source}"
            mac.append(f"activation-yield {op} false")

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
    for profile in (("balanced",) if smoke else ("balanced", "balanced", "smooth")):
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
            samples = 10 if smoke else 2
            for n in range(-4, samples):
                mark("L")
                mac.append(f'compare "{mode}" {n} layer {60+n} ack 6 dispatch 50')
            mac.append(f'compare-summary "{mode}" {samples} p50 {60+(samples-1)//2} '
                       f'p95 {59+samples} max {59+samples}')
            mark("W")
            wheels = 240 if burst else (30 if smoke else 3)
            for n in range(1, wheels+1):
                action("wheel")
                probe.append(f"wheel={n} delta=-120 tick={tick}")
                tick += 10
                if n != 2:
                    mac.append(f'wheel-layer "{mode}" {n} latency 44 sent {10*n} layer {10*n+44}')
                    if burst:
                        mac[-1] += " pixels 1920 1080"
            if burst:
                for first in range(1, wheels + 1, 30):
                    timeline = []
                    for i in range(first, first + 30):
                        stamp = 10_000_000 * i
                        dispatch = 0 if i == 2 else stamp + 40_000_000
                        timeline.append(f"{stamp}/{stamp + 5_000_000}/{dispatch}")
                    mac.append(f"wheel-timeline {mode} {first} " + ",".join(timeline))
                mac += [f'wheel-native "{mode}" 240 pixels 1920 1080 sent 2400 dispatch 2440 layer 2444',
                        f'wheel-resolution "{mode}" reduced 0 native-after-last-ms 40 native-layer-ms 44']
            fps = 100 * (wheels - 2) / (wheels - 1)
            mac.append(f'wheel-summary "{mode}" events {wheels} hz 100 frames {wheels-1} fps {fps:g} unreadable 0 '
                       'repeated 0 p50 44 p95 44 max 44')
            mark("V")
            initial = False
    mac.append("PASS   : ViewerTests::liveTrusted()")
    pc.append("stop=viewer-quit")
    probe += ["destroyed=A", "destroyed=B"]
    return ["\n".join(lines) for lines in (mac, pc, probe)]


class TrustedLiveTest(unittest.TestCase):
    def test_unreadable_markers_do_not_supplement_displayed_counts(self):
        block = self.slow_motion()
        report = ('wheel-quality "single" invalid 0 mixed 2 inverse 1 prefix 1 '
                  'other 0 nearby 2 longest 3\n')
        trial = block.replace("wheel-summary", report + "wheel-summary").replace(
            "unreadable 0", "unreadable 4")
        original = compare_block(block, "single", 2, 30)
        measured = compare_block(trial, "single", 2, 30)
        self.assertEqual(measured.pop("marker_quality")["nearby"], 2)
        self.assertEqual(measured.pop("unreadable"), 4)
        del original["unreadable"]
        self.assertEqual(original, measured)
        for broken in (trial.replace("mixed 2", "mixed 1"), trial.replace("nearby 2", "nearby 5"),
                       trial.replace("longest 3", "longest 0"), trial.replace("longest 3", "longest 5"),
                       trial.replace(report, report * 2), trial.replace(report, report.replace(
                           '"single"', '"multi"')), trial.replace(report, "") + "\n" + report,
                       trial.replace(report, "not-" + report),
                       trial.replace(report, report + "extra row\n"),
                       trial.replace(report, report.rstrip() + " extra\n"),
                       trial.replace(report, report.replace('"single"', 'single')),
                       trial.replace(report, report.replace("mixed 2 inverse 1", "inverse 1 mixed 2")),
                       trial.replace(report, report.replace("mixed 2", "mixed 2 mixed 2")),
                       trial.replace(report, report.replace("mixed 2", "mixed 0").replace(
                           "other 0 nearby 2", "other 2 nearby 3"))):
            with self.assertRaises(ValueError):
                compare_block(broken, "single", 2, 30)

    @staticmethod
    def single_logs(*, smoke=False, burst=False):
        mac, pc, probe = example(0, smoke=smoke, burst=burst)
        mac = ('ICE "host/udp A:111 -> B:211"\ntest PAIR example\nlan-single-use approved\n' +
               mac[mac.index("compare-profile "):].replace(
                   "PASS   :", "lan-single-use closed\nPASS   :") +
               "\nTotals: 3 passed, 0 failed, 0 skipped")
        pc = ("ICE host/udp B:211 -> A:111\nconsent=pending\npeer=verified\n"
              "grants=15\nconsent=approved\n" +
              pc.split("paused=0 manual=0 link=0\n")[-1])
        return mac, pc, probe

    def test_smoke_requires_real_activation_and_cannot_replace_full_run(self):
        mac, pc, probe = self.single_logs(smoke=True)
        ops = [line.split()[1] for line in mac.splitlines() if line.startswith("activation-yield")]
        console = "".join(f"confirmed_activation op={op} id=9 key=1 active=1\n" for op in ops)
        result = single_smoke(mac, pc, probe, console)
        self.assertEqual((result["confirmed_activations"], result["wheels"]), (2, 120))
        args = ["mac", "host", "probe", "--smoke", "--single-use", "--sender"]
        self.assertTrue(parse_args(args + ["--activation-log", "console"]).sender)
        with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
            parse_args(args)
        with self.assertRaises(ValueError):
            single_smoke(mac, pc, probe, console, sender=True)
        traced = self.sender_logs(pc, 30, 4)
        traced_result = single_smoke(mac, traced, probe, console, sender=True)
        means = [r.pop("sender")["peak_interval_mean_after_ms"]
                 for r in traced_result["groups"]]
        self.assertEqual(means, [1, 2, 3, 4])
        self.assertEqual(traced_result, result)
        with self.assertRaises(ValueError):
            single_smoke(mac, traced, probe, "", sender=True)
        with self.assertRaises(ValueError):
            single_use(mac, pc, probe, samples=10, wheels=30)
        with self.assertRaises(ValueError):
            single_smoke(*self.single_logs(), console)
        for bad in ("", console * 2, console.replace("active=1", "active=0"),
                    console.replace("key=1", "key=0"), console.replace("id=9", "id=1"),
                    "\n".join(reversed(console.splitlines()))):
            with self.assertRaises(ValueError):
                activation_receipts(mac, bad, 2)
        for flags in (["--smoke"], ["--single-use", "--smoke"],
                      ["--smoke", "--activation-log", "console"]):
            with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                parse_args(["mac", "host", "probe", *flags])

    def test_burst_needs_four_full_timelines_and_sender_evidence(self):
        mac, pc, probe = self.single_logs(smoke=True, burst=True)
        ops = re.findall(r"activation-yield (\d+) ", mac)
        console = "".join(f"confirmed_activation op={op} id=9 key=1 active=1\n" for op in ops)
        traced = self.sender_logs(pc, 240, 4)
        result = single_smoke(mac, traced, probe, console, sender=True, burst=True)
        self.assertEqual(result["level"], "L1-4x240")
        self.assertEqual((result["samples"], result["wheels"]), (40, 960))
        self.assertEqual(result["scroll_summary"]["native_stop_p95_ms"], 44)
        args = ["mac", "host", "probe", "--burst", "--single-use", "--activation-log", "console"]
        self.assertTrue(parse_args(args + ["--sender"]).burst)
        for invalid in (args, args + ["--sender", "--smoke"], args[:5] + ["--sender"]):
            with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                parse_args(invalid)
        for wrong in (mac.replace("wheel-timeline", "missing"), mac.replace("wheel-native", "missing")):
            with self.assertRaises(ValueError):
                single_smoke(wrong, traced, probe, console, sender=True, burst=True)
        with self.assertRaises(ValueError):
            single_smoke(mac, traced, probe, console, sender=True)
        with self.assertRaises(ValueError):
            single_use(mac, traced, probe, samples=10, wheels=240, sender=True)

    def test_single_use_motion_cannot_report_trusted_reconnects(self):
        mac, pc, probe = self.single_logs()
        result = single_use(mac, pc, probe, 2, 3)
        self.assertEqual(result["reconnects"], 0)
        self.assertEqual(len(result["groups"]), 12)
        self.assertNotIn("recovery_ms", result)
        with self.assertRaises(ValueError):
            verify(mac, pc, probe, samples=2, wheels=3)
        for bad, wrong in [(mac + "\nquick-complete 0", pc),
                           (mac.replace("lan-single-use approved", ""), pc),
                           (mac, pc.replace("grants=15", "grants=3")),
                           (mac, pc.replace("consent=pending", "op=1\nconsent=pending")),
                           (mac, pc + "\ninput-version=2 paused=1 manual=0 link=1")]:
            with self.assertRaises(ValueError):
                single_use(bad, wrong, probe, 2, 3)

    def test_sender_counters_require_scroll_workload(self):
        args = ["mac", "pc", "probe", "--sender"]
        self.assertTrue(parse_args(args).sender)
        self.assertTrue(parse_args(args + ["--single-use"]).sender)
        for invalid in (["--device-page"], ["--observe", "20"],
                        ["--single-use", "--passive", "10"]):
            with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                parse_args(args + invalid)

    def sender_logs(self, pc, size, groups):
        lines, wheels = [], 0
        for line in pc.splitlines():
            if "action=wheel " in line:
                track = wheels // size + 1
                if wheels % size == 0:
                    lines += [f"source=9 track={track} geometry=1",
                              f"video_sender={track} avc=1 packets=1 queue_us=0 "
                              "target_kbps=1300 tick_ms=1000"]
                wheels += 1
            lines.append(line)
            if "action=wheel " in line and wheels % size == 0:
                lines += [f"video_sender={track} avc=1 packets=3 queue_us={2000*track} "
                          "target_kbps=1200 tick_ms=2000"]
        self.assertEqual(wheels, size * groups)
        return "\n".join(lines)

    def test_sender_intervals_are_specific_to_the_selected_lan_track(self):
        for checker, logs in ((single_use, self.single_logs()), (verify, example(0))):
            mac, pc, probe = logs
            with self.assertRaises(ValueError):
                checker(mac, pc, probe, samples=2, wheels=3, sender=True)
            traced = self.sender_logs(pc, 3, 12)
            actual = checker(mac, traced, probe, samples=2, wheels=3, sender=True)
            delays = [r.pop("sender")["peak_interval_mean_after_ms"] for r in actual["groups"]]
            self.assertEqual(delays, list(range(1, 13)))
            self.assertEqual(actual, checker(mac, pc, probe, samples=2, wheels=3))
            for old, new in [("track=7 ", "track=4 "), ("track=8 geometry=1", "track=8 geometry=2"),
                             ("video_sender=9 avc=1", "video_sender=9 avc=0"),
                             ("video_sender=11 avc=1", "video_sender=91 avc=1")]:
                self.assertIn(old, traced)
                with self.subTest(old=old), self.assertRaises(ValueError):
                    checker(mac, traced.replace(old, new, 1), probe, samples=2, wheels=3,
                            sender=True)

    @staticmethod
    def slow_motion():
        block = cuts(example(0)[0], "compare-start ")[0].split('wheel-layer ')[0]
        rows = [block, 'wheel-step "single" interval-ms 600']
        for n in range(1, 31):
            rows.append(f'wheel-layer "single" {n} latency 44 sent {600*n} '
                        f'layer {600*n+44} pixels 1920 1080')
        rows.extend(['wheel-summary "single" events 30 hz 1.667 frames 30 fps 1.6667 '
                     'unreadable 0 repeated 0 p50 44 p95 44 max 44',
                     'wheel-native "single" 30 pixels 1920 1080 sent 18000 '
                     'dispatch 18040 layer 18044',
                     'wheel-resolution "single" reduced 0 native-after-last-ms 40 '
                     'native-layer-ms 44'])
        return "\n".join(rows)

    def test_slow_steps_require_full_size_and_actual_spacing(self):
        block = self.slow_motion()
        self.assertEqual(compare_block(block, "single", 2, 30)["step_ms"], 600)
        for bad in (block.replace("interval-ms 600", "interval-ms 6010"),
                    block.replace("interval-ms 600", "interval-ms 700"),
                    block.replace('wheel-step "single"', 'wheel-step "multi"'),
                    block.replace('reduced 0', 'reduced 1'),
                    block.replace('pixels 1920 1080', 'pixels 960 540', 1),
                    "\n".join(line for line in block.splitlines()
                              if not line.startswith('wheel-layer "single" 12 '))):
            with self.assertRaises(ValueError):
                compare_block(bad, "single", 2, 30)

    def test_native_receipt_must_match_the_last_visible_marker(self):
        block = cuts(example(0)[0], "compare-start ")[0]
        preview = (block.replace("layer 54\n", "layer 54 pixels 960 540\n")
                   .replace("layer 74\n", "layer 74 pixels 960 540\n"))
        summary = 'wheel-resolution "single" reduced 2 native-after-last-ms 230'
        receipt = 'wheel-native "single" 3 pixels 1920 1080 sent 30 dispatch 260 layer 268'
        report = preview + receipt + "\n" + summary + " native-layer-ms 238\n"
        stats = compare_block(report, "single", 2, 3)
        self.assertEqual((stats["reduced_updates"], stats["native_dispatch_ms"],
                          stats["native_restore_ms"], stats["motion_sizes"]),
                         (2, 230, 238, [(960, 540)]))
        self.assertEqual(stats["native_after_visible_ms"], 194)
        for corrupt in (report.replace(receipt, ""), report + receipt,
                        report.replace("native-layer-ms 238", "native-layer-ms 230"),
                        report.replace('wheel-native "single" 3', 'wheel-native "single" 2'),
                        report.replace('wheel-native "single"', 'wheel-native "multi"'),
                        report.replace("reduced 2", "reduced 1"),
                        report.replace("dispatch 260", "dispatch 269"),
                        report.replace("pixels 1920 1080", "pixels 960 540"),
                        report.replace(" 960 540", " 1920 1080"),
                        report.replace(" pixels 960 540", "", 1),
                        report.replace("pixels 960 540", "pixels 600 300"),
                        report.replace("sent 30 dispatch", "sent 10 dispatch"),
                        report.replace(summary, ""), preview):
            with self.assertRaises(ValueError):
                compare_block(corrupt, "single", 2, 3)
        legacy = compare_block(block + summary, "single", 2, 3)
        self.assertEqual(legacy["native_dispatch_ms"], 230)
        self.assertNotIn("native_restore_ms", legacy)

    def test_unscaled_final_frame_is_its_own_native_receipt(self):
        block = cuts(example(0)[0], "compare-start ")[0]
        frame = (block.replace("layer 54\n", "layer 54 pixels 1920 1080\n")
                 .replace("layer 74\n", "layer 74 pixels 1920 1080\n"))
        frame += ('wheel-native "single" 3 pixels 1920 1080 sent 30 dispatch 71 layer 74\n'
                  'wheel-resolution "single" reduced 0 native-after-last-ms 41 native-layer-ms 44\n')
        row = compare_block(frame, "single", 2, 3)
        self.assertEqual((row["native_restore_ms"], row["reduced_updates"]), (44, 0))
        timeline = ("wheel-timeline single 1 10000000/23000000/50000000,"
                    "20000000/27000000/0,30000000/41000000/71000000\n")
        row = compare_block(frame + timeline, "single", 2, 3)
        self.assertEqual(row["native_after_visible_ms"], 0)
        # The final visible frame already has native dimensions. A different
        # dispatch time in the timeline cannot describe that same frame.
        with self.assertRaisesRegex(ValueError, "native dispatch"):
            compare_block(frame + timeline.replace("/71000000", "/62000000"),
                          "single", 2, 3)

    def test_observation_command_limits_match_live_session(self):
        names = ["viewer", "host", "probe"]
        for duration in (10, 1801, 9000, 10800, 28800):
            options = parse_args(names + ["--observe", str(duration), "--reselect"])
            self.assertEqual(options.observe, duration)
            self.assertTrue(options.reselect)
        for args in (["--observe", "0"], ["--observe", "9"], ["--observe", "28801"],
                     ["--reselect"], ["--observe", "100", "--device-page"]):
            with self.subTest(args=args), redirect_stderr(StringIO()):
                with self.assertRaises(SystemExit) as exit_code:
                    parse_args(names + args)
                self.assertEqual(exit_code.exception.code, 2)

    def test_comparison_checks_actual_route_and_codec(self):
        mac, _, _ = example(0)
        block = cuts(mac, "compare-start ")[0]
        relay = (block.replace("host/udp", "relay/udp")
                 .replace("H264", "VP8")
                 .replace("MediaFoundation", "libvpx")
                 .replace("VideoToolbox", "libvpx"))
        row = compare_block(relay, "single", 2, 3, "relay/udp", "VP8")
        self.assertEqual((row["max_gap_ms"], row["gaps_over_100_ms"],
                          row["wheel_p99"], row["p99"]), (20, 0, 44, 61))
        for invalid in (block, relay.replace("libvpx", "unknown", 1),
                        relay.replace("relay/udp", "relay/tcp")):
            with self.assertRaises(ValueError):
                compare_block(invalid, "single", 2, 3, "relay/udp", "VP8")

    @staticmethod
    def continuity_fixture(refuse=True, blur=False):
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
        seq = 0
        for i in range(11):
            if blur and i == 7:
                seq += 1
                mac.extend([f'op {seq} "blur" true source 9',
                            f'observe-blur 5600 op {seq} version 3'])
                pc.append(f"op={seq} source=9 geom=2 action=blur ok=1 target=0 epoch=17")
                seq += 1
                mac.extend([f'op {seq} "activate" true source 9',
                            f'observe-reselect 1 before 7 at 5678 op {seq} ack 12 version 3'])
                pc.append(f"op={seq} source=9 geom=2 action=activate ok=1 target=9 epoch=17")
            seq += 1
            accepted = not refuse or i != 6
            key = "text" if i else "activate"
            mac.append(f'op {seq} "{key}" {str(accepted).lower()} source 9')
            pc.append(f"op={seq} source=9 geom=2 action={key} ok={int(accepted)} "
                      f"target={9 if accepted else 0} epoch=17")
            if i:
                mac.append(f"observe-mark {i} at {1000*i-999} op {seq} "
                           f"accepted {str(accepted).lower()} ack 10 layer {54 if accepted else -1} "
                           f"version {1 if i <= 6 else 3}")
                if accepted:
                    probe.append(f"window=A marker=L foreground=1 shift=0 tick={i*1000}")
        failures = int(refuse)
        mac += [f"observe-end 10004 utc 13004 sent 10 completed {10-failures} version 3 "
                f"misses {failures} recoveries {failures} max-hold-ms 42 gap-ms 1700",
                "PASS   : ViewerTests::liveTrusted()"]
        pc.append("stop=viewer-quit")
        probe += ["destroyed=A", "destroyed=B"]
        return ["\n".join(lines) for lines in (mac, pc, probe)]

    def single_observation(self):
        mac, host, probe = self.continuity_fixture(False)
        mac = ('ICE "host/udp A:401 -> B:501"\ntest PAIR example\nlan-single-use approved\n' +
               mac[mac.index("compare-start"):].replace("version 3", "version 1").replace(
                   "PASS   :", "lan-single-use closed\nPASS   :") +
               "\nTotals: 3 passed, 0 failed, 0 skipped")
        host = host[host.index("ICE host/udp B:501"):].replace(
            "peer=verified", "consent=pending\npeer=verified")
        return mac, host, probe

    def test_single_use_observation_has_no_rejoin_or_recovery(self):
        mac, host, probe = self.single_observation()
        result = single_use(mac, host, probe, observe=10)
        self.assertEqual((result["completed"], result["reconnects"], result["single_use"]),
                         (10, 0, True))
        for bad, failed in ((mac.replace("version 1", "version 3", 1), host),
                            (mac.replace("observe-end", "observe-hold 20 true\nobserve-end"), host),
                            (mac.replace("lan-single-use closed", ""), host),
                            (mac.replace("misses 0 recoveries 0", "misses 1 recoveries 1"), host),
                            (mac, host + "\nop=55 source=9 geom=2 action=blur ok=1"),
                            (mac, host.replace("grants=15", "grants=511"))):
            with self.assertRaises(ValueError):
                single_use(bad, failed, probe, observe=10)
        names = ["mac", "host", "probe", "--single-use"]
        self.assertEqual(parse_args(names + ["--observe", "3600"]).observe, 3600)
        for extra in (["--device-page"], ["--idle", "10"], ["--observe", "20", "--reselect"]):
            with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                parse_args(names + extra)

    def test_single_observation_snapshot(self):
        mac, host, probe = self.single_observation()
        mac = mac.split("observe-mark 9 ")[0]
        host = host.split("stop=")[0]
        probe = probe.split("destroyed=")[0]
        result = single_use(mac, host, probe, observe=10, progress=True)
        self.assertEqual((result["status"], result["checked"], result["input_generation"],
                          result["last_visible_ms"]), ("incomplete", 8, 1, 7055))
        self.assertNotIn("duration_ms", result)
        self.assertNotIn("401", str(result))
        with self.assertRaises(ValueError):
            single_use(mac, host, probe, observe=10)
        with self.assertRaises(ValueError):
            single_use(*self.single_observation(), observe=10, progress=True)
        for bad in ((mac.replace("observe-mark 7", "observe-mark 1"), host, probe),
                    (mac.replace("accepted true", "accepted false"), host, probe),
                    (mac.replace("version 1", "version 2", 1), host, probe),
                    (mac + "observe-hold 42\n", host, probe),
                    (mac, host.replace("grants=15", "grants=31"), probe),
                    (mac, host.replace("op=7 ", "op=67 "), probe),
                    (mac, host.replace("target=9", "target=10"), probe),
                    (mac, host + "\ninput-version=2 paused=1", probe),
                    (mac, host + "\nstop=viewer-quit", probe),
                    (mac, host, probe.replace("tick=6000", "tick=5000")),
                    (mac, host, probe.replace("foreground=1", "foreground=0")),
                    (mac, host, probe + "down=A tick=11300\n"),
                    (mac, host, probe.split("tick=7000")[0])):
            with self.assertRaises(ValueError):
                single_use(*bad, observe=10, progress=True)
        args = ["mac", "host", "probe", "--progress"]
        self.assertTrue(parse_args(args + ["--single-use", "--observe", "10"]).progress)
        for extra in ([], ["--single-use"], ["--observe", "10"]):
            with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                parse_args(args + extra)

    def test_explicit_focus_selection(self):
        logs = self.continuity_fixture(False, True)
        report = continuity(*logs, 10, True, strict=True)
        self.assertEqual(report["blur_to_layer_ms"], [455])
        self.assertEqual(report["resumed_to_layer_ms"], [])
        self.assertEqual(report["completed"], 10)
        for index, before, after in [
            (0, "op 8 \"blur\"", "op 8 \"blur\" false source 9\nop 8 \"blur\""),
            (0, "observe-blur 5600 op 8", "observe-blur 5600 op 7"),
            (1, "op=8 source=9", "op=8 source=7"),
            (1, "action=blur ok=1", "action=blur ok=0"),
            (0, "before 7", "before 8"),
            (0, "observe-blur 5600", "observe-blur 7400"),
        ]:
            broken = logs.copy()
            self.assertIn(before, broken[index])
            broken[index] = broken[index].replace(before, after, 1)
            with self.subTest(change=after), self.assertRaises(ValueError):
                continuity(*broken, 10, True, strict=True)

    def test_missing_continuous_progress(self):
        mac, host, probe = self.continuity_fixture(False)
        mac = mac.replace("observe-start 10 ", "observe-start 32 ").replace(
            "observe-end 10004 utc 13004", "observe-end 32004 utc 35004")
        with self.assertRaisesRegex(ValueError, "long gap"):
            continuity(mac, host, probe, 32, strict=True)

    def test_continuity(self):
        logs = self.continuity_fixture()
        result = continuity(*logs, 10)
        self.assertEqual(result["refused"], 1)
        self.assertEqual(result["max_visible_gap_ms"], 2000)
        with self.assertRaisesRegex(ValueError, "input refused"):
            continuity(*logs, 10, strict=True)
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

        # Add exactly one acknowledged activation of the original target after
        # recovery. The rejected marker stays rejected and is never replayed.
        for n in range(11, 7, -1):
            logs[0] = logs[0].replace(f"op {n} ", f"op {n+1} ")
            logs[1] = logs[1].replace(f"op={n} ", f"op={n+1} ")
        logs[0] = logs[0].replace('op 9 "text"',
                                  'observe-hold 5600 false version 3 utc 8600\n'
                                  'op 8 "activate" true source 9\n'
                                  'observe-reselect 1 before 7 at 5678 op 8 ack 12 version 3\n'
                                  'op 9 "text"')
        logs[1] = logs[1].replace('op=9 ', 'op=8 source=9 geom=2 action=activate ok=1 '
                                          'target=9 epoch=17\nop=9 ')
        result = continuity(*logs, 10, True)
        self.assertEqual(result["selections"], 1)
        self.assertEqual(result["resumed_to_layer_ms"], [455])
        with self.assertRaises(ValueError):
            continuity(*logs, 10)
        for index, before, after in [
            (0, "before 7", "before 6"), (0, "5678", "5510"), (0, "op 8 ack", "op 9 ack"),
            (0, "ack 12", "ack 400"), (0, "5600 false", "5600 true"),
            (0, "ack 12 version 3", "ack 12 version 1"), (1, "op=8 source=9", "op=8 source=8"),
        ]:
            broken = logs.copy()
            self.assertIn(before, broken[index])
            broken[index] = broken[index].replace(before, after, 1)
            with self.subTest(before=before), self.assertRaises(ValueError):
                continuity(*broken, 10, True)

    def test_device_page(self):
        mac = ["test PAIR example"]
        pc = []
        for i, (watch, fusion, rights) in enumerate([
                ("false", "true", 15), ("true", "true", 3), ("false", "false", 15)]):
            mac += [f'ICE "host/udp A:{100+i} -> B:{200+i}"',
                    f'home-launch {i} watch {watch} fusion {fusion} trusted '
                    f'{str(i != 0).lower()} rights {rights} tucked true']
            pc += [f"ICE host/udp B:{200+i} -> A:{100+i}", "consent=approved",
                   "peer=verified", f"grants={rights}"]
            if i:
                names = ("text", "mode", "text") if i == 1 else ("mode", "activate", "text")
                for op, name in enumerate(names, 1):
                    ok = i == 2 or name == "mode"
                    source = int(name != "mode") * 7
                    mac.append(f'op {op} "{name}" {str(ok).lower()} source {source}')
                    pc.append(f"op={op} source={source} geom=1 action={name} ok={int(ok)} "
                              f"target={source if ok else 0} epoch=4")
            pc.append("stop=viewer-quit")
        mac.append("PASS   : ViewerTests::liveDevicePage()")
        probe = "window=A marker=L foreground=1 shift=0 tick=1234\ndestroyed=A\ndestroyed=B"
        logs = ["\n".join(mac), "\n".join(pc), probe]
        self.assertEqual(device_page(*logs)["viewer_instances"], 3)
        self.assertFalse(device_page(*logs)["host_restarted"])
        # One nearby grant, either entered in the Mac field or approved on
        # Windows. The other two launches must never prompt or grant Agent.
        for method in ("pin", "allow"):
            prompt = ("Awaiting one nearby code on stdin" if method == "pin" else
                      "Waiting for explicit local approval on the test PC")
            current = logs[0].replace("test PAIR example", "").replace(
                "home-launch 0", f"{prompt}\nhome-nearby {method}\nhome-launch 0"
            ).replace("rights 15", "rights 130575")
            current = current.replace('op 2 "activate"', 'home-choice standard\nop 2 "activate"')
            pc_current = logs[1].replace("grants=15", "grants=130575")
            pc_current = re.sub(r"consent=approved\npeer=verified\n(grants=\d+)",
                                r"consent=pending\npeer=verified\n\1\nconsent=approved", pc_current)
            if method == "allow":
                pc_current = pc_current.replace("peer=verified\n", "", 1)
            self.assertEqual(device_page(current, pc_current, probe)["pair_method"], method)
            for bad, server in [
                    (current + "\n" + prompt, pc_current),
                    (current.replace(prompt, ""), pc_current),
                    (current, pc_current.replace("consent=pending", "consent=expired", 1)),
                    (current, pc_current.replace("grants=", "peer=verified\ngrants=", 1)),
                    (current.replace("home-choice standard", "home-choice hd"), pc_current),
                    (current.replace("home-nearby", "home-nearby invalid"), pc_current),
                    (current + "\ntest PAIR unexpected", pc_current),
                    (current.replace("rights 130575", "rights 15"), logs[1]),
                    (current, pc_current.replace("grants=3", "grants=130575")),
                    (current.replace("rights 130575", "rights 130815"),
                     pc_current.replace("grants=130575", "grants=130815"))]:
                with self.assertRaises(ValueError):
                    device_page(bad, server, probe)
        waiting = logs[0].replace('ICE "host/udp A:101',
                                  'home-await-restart\nhome-resume-after-restart\nICE "host/udp A:101')
        boot = logs[1].replace("ICE host/udp B:201", "qa-home-host-exited\nICE host/udp B:201")
        self.assertTrue(device_page(waiting, boot, probe)["host_restarted"])
        # A denied activation retains the same target, with a single explicit
        # desktop click in between. The keyboard never goes to the old focus.
        extra, host_extra = [], []
        for n, (name, ok, src) in enumerate([("activate", False, 7), ("mode", True, 0),
                                            ("down", True, 9), ("up", True, 9),
                                            ("mode", True, 0)], 4):
            extra.append(f'op {n} "{name}" {str(ok).lower()} source {src}')
            host_extra.append(f'op={n} source={src} geom=2 action={name} ok={int(ok)} '
                              f'target={src if ok else 0} epoch=5')
        client = waiting.replace('op 2 "activate"', '\n'.join(extra) +
                                 '\nhome-foreground desktop-click true\nop 2 "activate"')
        host = boot.replace('op=2 source=7 geom=1 action=activate',
                            '\n'.join(host_extra) + '\nop=2 source=7 geom=1 action=activate')
        down = "down=A tick=1020\n" + probe
        self.assertTrue(device_page(client, host, down)["foreground_recovered"])
        for a, b, c in [(client, host, probe), (client, host, down.replace("down=A", "down=B")),
                        (client, host, down + "\ndown=A tick=1400"),
                        (client.replace("false source 7\nop 5", "false source 3\nop 5"),
                         host.replace("op=4 source=7", "op=4 source=3"), down)]:
            with self.assertRaises(ValueError):
                device_page(a, b, c)
        for client, host in [(waiting, logs[1]), (logs[0], boot),
                             (waiting.replace("home-await-restart", "home-reboot"), boot),
                             (waiting, boot.replace("qa-home-host-exited", "qa-home-host-exited\n"
                                                   "qa-home-host-exited"))]:
            with self.assertRaises(ValueError):
                device_page(client, host, probe)
        for index, before, after in [
            (0, "test PAIR example", "test PAIR first PAIR second"),
            (0, "watch true", "watch false"), (0, "tucked true", "tucked false"),
            (0, "trusted true", "trusted false"), (0, "fusion false", "fusion true"),
            (0, 'op 3 "text" false', 'op 3 "text" true'),
            (1, "grants=3", "grants=15"), (1, "A:101", "A:105"),
            (1, "target=7", "target=8"), (1, "stop=viewer-quit", "stop=error"),
            (2, "window=A", "window=B"), (2, "marker=L", "marker=R"),
            (2, "destroyed=A", "window=A marker=L foreground=1 shift=0 tick=1235\ndestroyed=A"),
        ]:
            with self.subTest(before=before):
                broken = logs.copy()
                self.assertIn(before, broken[index])
                broken[index] = broken[index].replace(before, after, 1)
                with self.assertRaises(ValueError):
                    device_page(*broken)

    def test_reconcile(self):
        for idle in (0, 90):
            data = verify(*example(idle), idle=idle, samples=2, wheels=3)
            self.assertEqual((len(data["groups"]), data["samples"], data["wheels"]), (12, 24, 36))
            self.assertEqual(data["markers"], 96 + int(bool(idle)))
            self.assertEqual(data.get("first_response_ms"), 56 if idle else None)

    def test_reconnect_phases(self):
        mac, host, probe = example(0)
        # The 11th connection starts the interaction fixture and is not a
        # startup sample. Keep open and displayed timing from the same trial.
        openings = [100, 450, 600, 530, 400, 510, 580, 500, 590, 480, 1200]
        layers = [700, 520, 800, 660, 642, 635, 659, 611, 640, 560, 30000]
        for opened, layer in zip(openings, layers):
            mac = mac.replace("open-ms 99 first-layer-ms 660",
                              f"open-ms {opened} first-layer-ms {layer}", 1)
        data = verify(mac, host, probe, samples=2, wheels=3)
        self.assertEqual(data["first_layer_ms"], layers[:10])
        desktop, standard = (data["startup"][key] for key in ("desktop", "standard"))
        self.assertEqual((desktop["count"], desktop["watch"], standard["watch"]), (5, 2, 3))
        self.assertEqual(desktop["after_open_ms"], dict(median=200, worst=600))
        self.assertEqual(desktop["first_layer_ms"], dict(median=659, worst=800))
        self.assertEqual(standard["first_layer_ms"], dict(median=611, worst=660))
        self.assertEqual(standard["open_ms"], dict(median=500, worst=530))
        with self.assertRaises(ValueError):
            verify(mac.replace("open-ms 600", "open-ms 801", 1), host, probe,
                   samples=2, wheels=3)

    def test_catalog_startup(self):
        mac, host, probe = example(0)
        parts = host.split("consent=approved")
        desktop = "catalog_start=desktop required=0 ready=0 elapsed_us=340"
        standard = "catalog_start=fusion required=1 ready=1 elapsed_us=321000"
        # Standby comparison sessions can switch again after startup.
        trace = parts[0]
        for i, rest in enumerate(parts[1:]):
            row = desktop if i % 2 and i < 11 else standard
            trace += "consent=approved\n" + row + "\n" + standard + rest
        stats = verify(mac, trace, probe, samples=2, wheels=3)["startup"]
        self.assertEqual(stats["desktop"]["catalog_deferred"], 5)
        self.assertEqual(stats["desktop"]["catalog_us"]["median"], 340)
        self.assertEqual(stats["standard"]["catalog_deferred"], 0)
        self.assertEqual(stats["standard"]["catalog_us"]["worst"], 321000)
        for missing in ("", standard, desktop.replace("required=0", "required=1")):
            with self.assertRaises(ValueError):
                verify(mac, trace.replace(desktop, missing, 1), probe, samples=2, wheels=3)
        with self.assertRaises(ValueError):
            verify(mac, trace.replace("ready=1", "ready=0"), probe, samples=2, wheels=3)

    def test_stop_summary_separates_native_redraw_and_input_deadline(self):
        def segment(delays, native):
            ticks, motion = [], []
            for index, wait in enumerate(delays, 1):
                sent = index * 10_000_000
                ticks.append(f"{sent}/{sent + 1_000_000}/{sent + 2_000_000}")
                motion.append(("single", str(index), str(wait / 1e6),
                               str(sent / 1e6), str((sent + wait) / 1e6)))
            log = ("wheel-timeline single 1 " + ",".join(ticks) +
                   f'\nwheel-summary "single" events {len(delays)} hz 100 ')
            row = wheel_timeline(log, "single", len(delays), motion)
            return dict(row, native_restore_ms=native)

        # Positions are counted even when their printed milliseconds round
        # to 100.000 or 1000.000. One late event out of 20 leaves P95 at 100.
        a = segment([100_000_000] * 19 + [999_999_999], 1200)
        b = segment([100_000_000] * 18 + [100_000_001, 1_000_000_000], 1300)
        self.assertEqual(a["wheel_inputs"]["at_least_1s"], 0)
        self.assertEqual(b["wheel_inputs"]["at_least_1s"], 1)
        lan = scroll_summary([a, b], lan=True)["scroll_summary"]
        self.assertEqual((lan["events"], lan["lan_segments_within_100_ms"]), (40, 1))
        self.assertEqual((lan["slowest_segment"], lan["slowest_stop_segment"]), (2, 2))
        self.assertEqual((lan["stop_p95_ms"], lan["native_stop_p95_ms"]), (1000, 1300))
        # Stop P95 is one sample per segment. It is not the maximum for 20.
        quick = segment([10_000_000] * 20, 25)
        relay = scroll_summary([quick] * 19 + [b], lan=False)["scroll_summary"]
        self.assertNotIn("lan_segments_within_100_ms", relay)
        self.assertEqual((relay["stop_p95_ms"], relay["stop_max_ms"]), (10, 1000))
        self.assertEqual((relay["slowest_segment"], relay["slowest_input"]), (20, 20))
        self.assertEqual(relay["native_stop_p95_ms"], 25)
        del a["native_restore_ms"]
        partial = scroll_summary([a, b], lan=False)["scroll_summary"]
        self.assertNotIn("native_stop_p95_ms", partial)
        with self.assertRaises(ValueError):
            scroll_summary([a, {}], lan=True)

    def test_wheel_waits_include_positions_between_visible_markers(self):
        mac, host, probe = example(0)
        legacy = verify(mac, host, probe, samples=2, wheels=3)
        self.assertNotIn("wheel_inputs", legacy["groups"][0])
        self.assertNotIn("scroll_summary", legacy)
        data = "10000000/23000000/50000000,20000000/27000000/0,30000000/41000000/67000000"
        extra = ""
        for line in mac.splitlines():
            if line.startswith("wheel-summary "):
                mode = line.split()[1].strip('"')
                extra += f"wheel-timeline {mode} 1 {data}\n"
            extra += line + "\n"
        result = verify(extra, host, probe, samples=2, wheels=3)
        for row in result["groups"]:
            self.assertEqual(row["wheel_p95"], 44)
            # The second input only shows up with the third input's frame.
            self.assertEqual(row["wheel_inputs"],
                             dict(events=3, unique_layers=2, first_ms=44, p50_ms=44,
                                  p95_ms=54, max_ms=54, over_200_ms=0,
                                  dispatch_p95_ms=47, layer_after_dispatch_p95_ms=7,
                                  ack_p95_ms=13, max_ack_ms=13,
                                  over_100_ms=0, at_least_1s=0, slowest_input=2,
                                  slowest_ns=54_000_000,
                                  stop=dict(visible_ms=44, ack_ms=11, dispatch_ms=37,
                                            dispatch_minus_ack_ms=26, after_dispatch_ms=7)))
        self.assertEqual(result["scroll_summary"]["stop_p95_ms"], 44)
        self.assertEqual(result["scroll_summary"]["lan_segments_within_100_ms"], 12)
        self.assertEqual(result["scroll_summary"]["slowest_input"], 2)
        self.assertNotIn("native_stop_p95_ms", result["scroll_summary"])
        # An input acknowledgement can arrive after the image. Do not
        # silently clip the signed interval or subtract unrelated quantiles.
        later = verify(extra.replace("41000000/67000000", "81000000/67000000"),
                       host, probe, samples=2, wheels=3)
        stop = later["groups"][0]["wheel_inputs"]["stop"]
        self.assertEqual((stop["visible_ms"], stop["ack_ms"],
                          stop["dispatch_minus_ack_ms"]), (44, 51, -14))
        old = cuts(mac, "compare-start ")[0]
        header, rest = old.split("\n", 1)
        with self.assertRaisesRegex(ValueError, "missing scroll input timeline"):
            compare_block(header + ' profile "balanced" cap 30\n' + rest, "single", 2, 3)
        chunk = "wheel-timeline single 1 " + data
        self.assertIn(chunk, extra)
        for old, new in [(chunk, ""), (chunk, chunk + "\n" + chunk),
                         ("single 1 10000000", "single 2 10000000"),
                         ("single 1 10000000", "desktop 1 10000000"),
                         ("10000000/23000000", "11000000/23000000"),
                         (",20000000/27000000/0", ""), ("hz 100", "hz 101"),
                         ("23000000/50000000", "23000000/60000000"),
                         ("27000000/0", "27000000/48000000"),
                         ("41000000/67000000", "41000000/0"),
                         ("20000000/27000000", "20000000/19000000"),
                         ("20000000/27000000", "20000000/42000000"),
                         ("20000000/27000000", "10000000/27000000")]:
            self.assertIn(old, extra)
            with self.subTest(change=new), self.assertRaises(ValueError):
                verify(extra.replace(old, new, 1), host, probe, samples=2, wheels=3)

    def test_wheel_displacement(self):
        mac, host, probe = example(0)

        def combined(a, b):
            # Keep the tick of the second message, the actual notification.
            lines = probe.splitlines()
            i = next(i for i, line in enumerate(lines) if line.startswith(f"wheel={a} "))
            lines[i + 1] = lines[i + 1].replace("delta=-120", f"delta={b}")
            lines.pop(i)
            return "\n".join(lines)

        # This fixture paints 1 and 3. Merging 2 into 3 leaves both possible.
        result = verify(mac, host, combined(2, -240), samples=2, wheels=3)
        self.assertEqual((result["wheels"], result["wheel_notifications"]), (36, 35))
        for bad in (combined(1, -240), combined(2, -120), combined(2, -360),
                    combined(2, -180), combined(2, 240), combined(2, 0),
                    probe + "\nunexpected-wheel window=B foreground=1 delta=-120"):
            with self.assertRaises(ValueError):
                verify(mac, host, bad, samples=2, wheels=3)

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
            (0, "QVariant(qlonglong, 1920) QVariant(qlonglong, 1080)",
                "QVariant(qlonglong, 0) QVariant(qlonglong, 0)"),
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
