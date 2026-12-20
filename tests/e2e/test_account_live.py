import json
import unittest

from check_account_live import scroll_policy, sender_intervals, switch_timings, timings, verify


def example(relay, rounds=10, desktop_return=False):
    route = "relay/tcp" if relay else "host/udp"
    mac, host, marks = ["test PAIR fixture"], [], []
    if desktop_return:
        from test_desktop_return import interactive
        mac.append("return-sample 1234567")
        marks.extend(["return-sample=1234567", "opened=A rect=0,0,2560,1440 dpi=96"])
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
        elif desktop_return and i:
            client, pc, _ = interactive(desktop=not fusion)
            block = "desk-await " + client.split("desk-await ")[1].split("PASS   :")[0]
            if fusion:
                for event in ("await", "parked", "resumed", "feedback"):
                    block = block.replace("desk-" + event + " 0 ", "desk-" + event + " 1 ")
            else:
                block = block.replace("paint 0 1", "paint 1 0")
            mac.append(block.replace("host/udp", route))
            host.insert(len(host) - 3, "consent=pending")
            host.append("desktop=waiting" + pc.split("desktop=waiting")[1].split("stop=")[0])
            event = "L" if fusion else "CLICK"
            marks.append(f"window=A marker={event} foreground=1 shift=0 tick={len(marks)+5}")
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
    if desktop_return:
        mac.append("Totals: 3 passed, 0 failed, 0 skipped")
    marks.append("destroyed=A")
    return ["\n".join(rows) for rows in (mac, host, marks)]


class LiveEvidenceTest(unittest.TestCase):
    def test_scroll_policy_requires_negotiated_limits(self):
        header = 'compare-start "desktop" "relay/udp" kbps 4200 profile "custom" cap 30'
        row = 'wheel-update custom desktop 1000 {"fps":30,"kbps":4200}'
        sample = {"fps": 30, "kbps": 4200}
        text = header + "\n" + row + "\n" + row
        self.assertEqual(scroll_policy(text, "desktop", [sample, sample]),
                         {"profile": "custom", "kbps_cap": 4200})
        for wrong in (text.replace("kbps 4200", "kbps 8000"),
                      text.replace("cap 30", "cap 60"), text.replace("cap 30", ""),
                      text.replace("custom", "balanced", 1),
                      text.replace("custom desktop", "custom multi", 1),
                      text.replace("wheel-update", "invalid", 1)):
            with self.assertRaises(ValueError):
                scroll_policy(wrong, "desktop", [sample, sample])
        with self.assertRaises(ValueError):
            scroll_policy(text, "desktop", [sample, dict(sample, kbps=8000)])

    def test_sender_queue_tracks_publications_and_packet_deltas(self):
        host = """source=1 track=3 geometry=7 rect=0,0,1000,1000
video_sender=3 avc=0 packets=19 queue_us=18000 target_kbps=-1 tick_ms=1
video_sender=3 avc=0 packets=21 queue_us=30000 target_kbps=3200 tick_ms=1001
video_sender=4 avc=1 packets=10 queue_us=50000 target_kbps=300 tick_ms=990
op=7 source=1 geom=7 action=wheel ok=1 target=1
video_sender=3 avc=0 packets=21 queue_us=30000 target_kbps=2300 tick_ms=2002
video_sender=3 avc=0 packets=25 queue_us=40000 target_kbps=2500 tick_ms=3002
source=1 track=4 geometry=9 rect=0,0,1000,1000
op=12 source=1 geom=9 action=wheel ok=1 target=1
video_sender=4 avc=1 packets=11 queue_us=90000 target_kbps=300 tick_ms=4002"""
        groups = [{"codec": "VP8"}, {"codec": "H264"}]
        first, second = sender_intervals(host, groups, 1)
        self.assertEqual(first, dict(intervals=2, peak_interval_mean_before_ms=6,
                                     peak_interval_mean_after_ms=2.5, min_target_kbps=2300,
                                     after_last=dict(reports=2, crossing_mean_ms=None,
                                                     intervals=1, peak_mean_ms=2.5)))
        self.assertIsNone(second["peak_interval_mean_before_ms"])
        self.assertEqual(second["peak_interval_mean_after_ms"], 40)
        for old, new in [("packets=25", "packets=20"), ("avc=0", "avc=1"),
                         ("geom=7", "geom=6"), ("track=4", "track=3"),
                         ("target=1", "target=2"), ("track=3", "track=0"),
                         ("op=7", "source=1 track=0 geometry=7\nop=7"),
                         ("packets=21", "packets=19"), ("queue_us=18000", "queue_us=-1000"),
                         ("tick_ms=3002", "tick_ms=1"), ("packets=11", "packets=11 packets=4"),
                         ("queue_us=90000", "queue_us=500")]:
            with self.subTest(old=old, new=new), self.assertRaises(ValueError):
                sender_intervals(host.replace(old, new, 1), groups, 1)

    def test_sender_samples_after_final_wheel(self):
        host = """source=1 track=3 geometry=7
video_sender=3 avc=1 packets=1 queue_us=0 target_kbps=3200 tick_ms=1000
op=7 source=1 geom=7 action=wheel ok=1 target=1
video_sender=3 avc=1 packets=3 queue_us=8000 target_kbps=3200 tick_ms=2000
op=8 source=1 geom=7 action=wheel ok=1 target=1
"""
        def tail():
            return sender_intervals(host, [{"codec": "H264"}], 2)[0]["after_last"]

        # Good coverage of the burst does not cover the time after release.
        self.assertEqual(tail(), dict(reports=0, crossing_mean_ms=None,
                                      intervals=0, peak_mean_ms=None))
        host += "video_sender=3 avc=1 packets=5 queue_us=34000 target_kbps=2500 tick_ms=3000\n"
        self.assertEqual(tail(), dict(reports=1, crossing_mean_ms=13,
                                      intervals=0, peak_mean_ms=None))
        host += "video_sender=3 avc=1 packets=7 queue_us=36000 target_kbps=2500 tick_ms=4000\n"
        self.assertEqual(tail(), dict(reports=2, crossing_mean_ms=13,
                                      intervals=1, peak_mean_ms=1))

    def test_sender_checks_reported_packet_means_in_publication_order(self):
        host = """source=1 track=3 geometry=7 rect=0,0,1000,1000
video_sender=3 avc=1 packets=19 queue_us=18000 target_kbps=1801 tick_ms=1
op=7 source=1 geom=7 action=wheel ok=1 target=1
video_sender=3 avc=1 packets=21 queue_us=30000 target_kbps=3200 tick_ms=1001
video_sender=3 avc=1 packets=21 queue_us=30000 target_kbps=2300 tick_ms=2002
video_sender=3 avc=1 packets=25 queue_us=40000 target_kbps=2500 tick_ms=3002"""
        rows = [{"track": 3, "packetSendMs": 6.0004999, "encoderKbps": 3199.5},
                {"track": 3, "encoderKbps": 2300},
                {"track": 3, "packetSendMs": 2.5, "encoderKbps": 2500.49}]

        def check(items):
            text = 'compare-start "single"\n' + "".join(
                f"wheel-update balanced single {i} {json.dumps(item)}\n"
                for i, item in enumerate(items))
            return sender_intervals(host, [{"codec": "H264"}], 1, text)[0]

        self.assertEqual(check(rows)["viewer"],
                         dict(delay_samples=2, target_samples=3, peak_interval_mean_ms=6))
        self.assertNotIn("viewer", check([{"track": 3}]))
        self.assertEqual(check(rows[::2])["viewer"]["target_samples"], 2)
        for bad in (rows[::-1], rows + rows[-1:], rows[1:2],
                    [dict(rows[0], packetSendMs=6.00051)],
                    [dict(rows[0], encoderKbps=3199.49)],
                    [dict(rows[0], track=4)], [dict(rows[0], track=3.0)],
                    [dict(rows[0], packetSendMs=True)], [dict(rows[0], encoderKbps=None)],
                    [dict(rows[0], packetSendMs=float("nan"))],
                    [rows[0], dict(rows[1], packetSendMs=0), rows[-1]]):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                check(bad)

    def test_short_peaks_use_the_exact_report_and_track(self):
        host = """source=1 track=3 geometry=7
video_sender=3 avc=1 packets=10 queue_us=0 target_kbps=3000 tick_ms=1000
op=7 source=1 geom=7 action=wheel ok=1 target=1
video_sender=3 avc=1 packets=110 queue_us=2400000 target_kbps=2000 short_samples=3 short_peak_us=480001 tick_ms=2000
video_sender=3 avc=1 packets=210 queue_us=4800000 target_kbps=2000 short_samples=2 short_peak_us=40000 tick_ms=3000
video_sender=3 avc=1 packets=310 queue_us=4800000 target_kbps=2000 short_samples=1 short_peak_us=0 tick_ms=4000"""
        initial = dict(track=3, reportAtMs=1000, encoderKbps=3000)
        first = dict(track=3, reportAtMs=2000, packetSendMs=24, encoderKbps=2000,
                     shortSendPeakMs=480.0006, shortSendSamples=3)
        second = dict(first, reportAtMs=3000, shortSendPeakMs=40, shortSendSamples=2)
        zero = dict(first, reportAtMs=4000, packetSendMs=0,
                    shortSendPeakMs=0, shortSendSamples=1)

        def check(items, log=host):
            text = 'compare-start "single"\n' + "".join(
                f"wheel-update balanced single {i} {json.dumps(item)}\n"
                for i, item in enumerate(items))
            return sender_intervals(log, [{"codec": "H264"}], 1, text)[0]

        # A delayed report may be skipped by the regular sampling interval.
        summary = check([first, zero])
        self.assertEqual(summary["viewer"]["short_samples"], 4)
        self.assertEqual(summary["viewer"]["short_peak_ms"], 480.001)
        self.assertEqual(summary["short_samples"], 6)
        self.assertEqual(summary["short_peak_ms"], 480.001)
        self.assertEqual(check([initial, first, second])["viewer"]["target_samples"], 3)
        absent = {k: v for k, v in first.items() if not k.startswith("short")}
        for broken in ([absent], [dict(absent, shortSendSamples=3)],
                       [dict(first, shortSendPeakMs=480.0003)],
                       [dict(first, shortSendSamples=True)], [dict(first, shortSendPeakMs=True)],
                       [dict(first, shortSendSamples=2)], [dict(first, reportAtMs=3000)],
                       [dict(first, reportAtMs=2000.)], [dict(first, reportAtMs=0)],
                       [first, first], [second, first], [dict(first, shortSendPeakMs=None)]):
            with self.subTest(broken=broken), self.assertRaises(ValueError):
                check(broken)
        for change in ("short_samples=0", "short_samples=9", "short_samples=3.0",
                       "short_samples=3 short_samples=3", ""):
            with self.subTest(change=change), self.assertRaises(ValueError):
                check([zero], host.replace("short_samples=3", change))

    def test_sender_pipeline_tracks_async_stalls_without_asserting_losses(self):
        host = """source=1 track=3 geometry=7
video_sender=3 avc=0 captured=4 pushed=3 repeated=0 encoded=2 sent=1 packets=10 queue_us=2000 target_kbps=4800 tick_ms=1000
op=8 source=1 geom=7 action=wheel ok=1 target=1
video_sender=3 avc=0 captured=5 pushed=4 repeated=1 encoded=2 sent=2 packets=12 queue_us=8000 target_kbps=2400 tick_ms=2000
video_sender=3 avc=0 captured=5 pushed=4 repeated=1 encoded=5 sent=4 packets=14 queue_us=9000 target_kbps=2500 tick_ms=3000"""
        groups = [{"codec": "VP8"}]
        pipeline = sender_intervals(host, groups, 1)[0]["pipeline"]
        self.assertEqual(pipeline, dict(intervals=2, captured=1, pushed=1, repeated=1,
                                        encoded=3, sent=3, submitted_without_encode=1))
        for old, new in [("pushed=3", "pushed=5"), ("repeated=0", "repeated=-1"),
                         ("repeated=1", ""), ("captured=5", "captured=3"),
                         ("encoded=5", "encoded=1"), ("sent=4", "sent=0")]:
            with self.subTest(old=old), self.assertRaises(ValueError):
                sender_intervals(host.replace(old, new, 1), groups, 1)

    def test_single_use_excludes_reconnect_metrics(self):
        mac, pc, probe = example(True, 0)
        mac = (mac.replace("live-account ", "live-single-use approved\nlive-account ")
               .replace("PASS   :", "live-single-use closed host-offline\nPASS   :") +
               "\nTotals: 3 passed, 0 failed, 0 skipped")
        pc = pc.replace("peer=verified", "consent=pending\npeer=verified")
        result = verify(mac, pc, probe, True, rounds=0, single_use=True)
        self.assertTrue(result["single_use"])
        self.assertEqual(result["reconnects"], 0)
        self.assertNotIn("first_layer_median_ms", result)
        for n, flag in ((0, False), (1, True), (1, False)):
            with self.assertRaises(ValueError):
                verify(mac, pc, probe, True, rounds=n, single_use=flag)
        for bad, wrong in ((mac.replace("host-offline", "host-online"), pc),
                           (mac.replace("live-single-use closed", ""), pc),
                           (mac, pc.replace("consent=pending", "consent=expired")),
                           (mac, pc.replace("grants=15", "grants=65551")),
                           (mac, pc + "\nstop=peer-closed")):
            with self.assertRaises(ValueError):
                verify(bad, wrong, probe, True, rounds=0, single_use=True)

    def test_desktop_return_cannot_mix_accounts_views_or_permissions(self):
        trial = example(True, 4, desktop_return=True)
        for udp in (False, True):
            route = "relay/udp" if udp else "relay/tcp"
            logs = [s.replace("relay/tcp", route) for s in trial]
            opts = dict(relay=True, rounds=4, udp=udp, desktop_return=True)
            result = verify(*logs, **opts)
            self.assertEqual([r["view"] for r in result["returns"]], ["desktop", "standard"])
            self.assertEqual((result["markers"], result["watch_denied"]), (15, 2))
            with self.assertRaises(ValueError):
                verify(*logs, relay=True, rounds=4, udp=udp)
            for slot, old, new in (
                    (0, "desk-await 0", "desk-await 1"),
                    (0, f'versions 1 6 route "{route}"', 'versions 1 6 route "host/udp"'),
                    (0, "paint 1 0", "paint 0 1"),
                    (1, "desktop=ready", "desktop=ready\nop=9"),
                    (1, "grants=3", "grants=3\ndesktop=ready"),
                    (1, "desktop=waiting", "desktop=resumed"),
                    (2, "marker=CLICK", "marker=L"),
                    (2, "shift=0", "shift=1")):
                bad = list(logs)
                self.assertIn(old, bad[slot])
                bad[slot] = bad[slot].replace(old, new, 1)
                with self.assertRaises(ValueError):
                    verify(*bad, **opts)

    def test_switch_requires_matching_live_epoch_and_view(self):
        first = "view-switch 1 desktop epoch 12 first-layer-ms 432"
        second = "view-switch 2 fusion epoch 14 first-layer-ms 563"
        viewer = f"{first}\n{second}"
        host = "\n".join(f"op={i} source=0 geom=0 action=mode ok=1 target=0 epoch={i}"
                         for i in (12, 14))
        stats = switch_timings(viewer, host, 2)
        self.assertEqual(stats["desktop"]["n"], 1)
        self.assertEqual(stats["fusion"]["p95"], 563)
        for mac, pc in [(first, host), (viewer + "\n" + second, host),
                        (second + "\n" + first, host), (viewer, host.splitlines()[0]),
                        (viewer, host.replace("epoch=14", "epoch=13")),
                        (viewer.replace("fusion", "desktop"), host),
                        (viewer.replace("14", "12"), host.replace("14", "12")),
                        (viewer.replace("563", "16001"), host)]:
            with self.subTest(mac=mac, pc=pc), self.assertRaises(ValueError):
                switch_timings(mac, pc, 2)

    def test_timing_order_and_coverage(self):
        peer = dict(gather=1, local=6, remote=12, channel=30, verified=40)
        trace = dict(request=0, pending=65, authorized=188, peer=191, route=400,
                     verified=450, granted=460, decoded=600, display=712,
                     viewerPeer=peer, hostPeer=dict(peer, capture=430, submit=431))

        def report(current):
            rows = [dict(display=60000), trace, dict(trace, rejected=801),
                    dict(trace, rejected=810), current]
            return "\n".join(f"startup-ms {i} {json.dumps(row)}" for i, row in enumerate(rows))

        complete = dict(trace, input=800, ack=820)
        stats = timings(report(complete), 4)
        self.assertEqual(stats["display"]["n"], 4)
        self.assertEqual(stats["display"]["maximum"], 712)
        self.assertEqual(stats["watch_rejected"]["n"], 2)
        self.assertEqual(stats["input_to_ack"]["median"], 20)
        self.assertEqual(stats["host_capture_to_submit"]["median"], 1)
        for bad in [trace, dict(complete, display=5), dict(complete, rejected=819),
                    dict(complete, viewerPeer=None), dict(complete, verified=True),
                    dict(complete, ack=799)]:
            with self.assertRaises(ValueError):
                timings(report(bad), 4)
        with self.assertRaises(ValueError):
            timings(report(complete), 5)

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
