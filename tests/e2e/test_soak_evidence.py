"""Fail closed on incomplete or internally inconsistent long-run samples."""

import unittest

from check_stream import check, marker_balance, progress


def fixture(side, phases=360):
    viewer = side == "viewer"
    a, b = ("a" * 64, "b" * 64) if viewer else ("b" * 64, "a" * 64)
    lines = [f"local={a} accepted={b}", "ice=host/udp"]
    total = 0
    for i in range(phases):
        n = (1, 3, 9)[min(i, 2)]
        total += 10 * n
        data = ("decoded_n=2 decoded_p50=11 decoded_p95=22 decoded_peak=33 "
                f"gap_n={9 * n} gap_p50=14 gap_p95=25 gap_peak=36" if viewer else
                "echo_n=4 echo_p50=1 echo_p95=2 echo_peak=3")
        lines.append(f"phase={i} windows={n} seconds={(i + 1) * 120} count={10 * n} "
                     f"min=10 total={total} stale=0 accepted={(i + 1) * 3} "
                     f"rejected=5 obsolete=5 pauses=4 rss_kib=100 cpu_s={i} {data}")
        if i == 4:
            if viewer:
                lines.extend(["viewer_hold=1 elapsed_ms=601000 utc_ms=901000 remote_token=0",
                              "viewer_hold=0 elapsed_ms=603250 utc_ms=903250 remote_token=13"])
            else:
                lines.extend(["host_hold=1 utc_ms=1001000", "host_hold=0 utc_ms=1003000"])
    decoded = phases * 2 if viewer else 0
    lines.append(f"done=1 side={side} phases={phases} total={total} fresh={phases * 3} discarded=5 "
                 f"decoded={decoded} after_recovery={max(0, decoded - 1)}")
    return lines


def traced_pair():
    result = []
    for side in ("viewer", "host"):
        rows = fixture(side, 15)
        out = rows[:2] + ["trace=markers phases=15"]
        for row in rows[2:]:
            if row.startswith("phase="):
                i = int(row.split()[0].split("=")[1])
                base = 120000 * i + (5000 if i == 5 else 0)
                a = 3 * i + 1
                # The two clocks have different origins. Every third action
                # replaces the second one before a frame can be submitted.
                if side == "host":
                    out.extend([f"mark=accept id={a} elapsed_ms={base+11}",
                                f"mark=draw id={a} elapsed_ms={base+12}",
                                f"mark=accept id={a+1} elapsed_ms={base+13}",
                                f"mark=accept id={a+2} elapsed_ms={base+14}",
                                f"mark=draw id={a+2} elapsed_ms={base+15}"])
                    row += f" mark_drawn={2*i+2} mark_replaced={i+1} mark_waiting=0"
                else:
                    out.extend([f"mark=send id={a} elapsed_ms={base+101}",
                                f"mark=send id={a+1} elapsed_ms={base+102}",
                                f"mark=send id={a+2} elapsed_ms={base+103}",
                                f"mark=seen id={a+2} elapsed_ms={base+104}",
                                f"mark=seen id={a} elapsed_ms={base+105}"])
            out.append(row)
        result.append("\n".join(out))
    return result


class SoakEvidenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pair = [fixture("viewer"), fixture("host")]

    def test_drawn_replaced_and_waiting_do_not_count_twice(self):
        viewer, host = fixture("viewer", 240), fixture("host", 240)
        for n, line in enumerate(host):
            if line.startswith("phase="):
                i = int(line.split()[0].split("=")[1]) + 1
                host[n] += f" mark_drawn={i*2} mark_replaced={i-1} mark_waiting=1"
        a, b = "\n".join(viewer), "\n".join(host)
        self.assertEqual(check(a, b, "workday")["marker_draws"],
                         dict(drawn=480, replaced_before_draw=239, waiting=1,
                              drawn_without_match=0))
        # A running snapshot may have frames in flight.
        partial = progress("\n".join(viewer[:-1]), "\n".join(host[:-1]), "workday")
        self.assertNotIn("drawn_without_match", partial["marker_draws"])
        for before, after in ((" mark_waiting=1", ""),
                              (" mark_waiting=1", " mark_waiting=2"),
                              ("mark_drawn=2 ", "mark_drawn=1 "),
                              ("mark_drawn=6 mark_replaced=2", "mark_drawn=8 mark_replaced=0"),
                              ("mark_drawn=480 mark_replaced=239", "mark_drawn=479 mark_replaced=240")):
            with self.subTest(before=before, after=after), self.assertRaises(ValueError):
                check(a, b.replace(before, after, 1), "workday")

    def run_variant(self, side, line, values):
        rows = [list(log) for log in self.pair]
        row = dict(part.split("=") for part in rows[side][line].split())
        self.assertTrue(values.keys() <= row.keys())
        self.assertTrue(any(row[k] != str(v) for k, v in values.items()))
        row.update(values)
        rows[side][line] = " ".join(f"{k}={v}" for k, v in row.items())
        with self.subTest(side=side, line=line, change=values), self.assertRaises(ValueError):
            check(*("\n".join(log) for log in rows), "soak")

    def test_complete_pair(self):
        result = check(*("\n".join(log) for log in self.pair), "soak")
        self.assertEqual((result["fresh"], result["decoded"], result["obsolete"]),
                         (1080, 720, 5))
        self.assertEqual((result["viewer_holds"], result["host_holds"], result["hold_ms"]),
                         (1, 1, [2250]))

    def test_in_progress_never_passes_final_check(self):
        viewer = "\n".join(fixture("viewer", 7)[:-1])
        host = "\n".join(fixture("host", 6)[:-1])
        for mode, count in (("workday", 240), ("soak", 360)):
            result = progress(viewer, host, mode)
            self.assertEqual((result["status"], result["common_intervals"],
                              result["planned_intervals"]), ("incomplete", 6, count))
            self.assertEqual(result["viewer"]["decoded_markers"], 14)
            self.assertEqual(result["markers"]["accepted"], 18)
            self.assertEqual(result["markers"]["decoded"], 12)
            self.assertEqual(result["host"]["worst_interval_p95_ms"], 2)
            self.assertNotIn("a" * 64, str(result))
            with self.assertRaises(ValueError):
                check(viewer, host, mode)
        with self.assertRaises(ValueError):
            progress(viewer, host, "matrix")
        with self.assertRaises(ValueError):
            progress(*("\n".join(log) for log in self.pair), "soak")
        for old, new in (("phase=6", "phase=5"), ("decoded_n=2", "decoded_n=100"),
                         ("seconds=120 ", "seconds=30 "), ("min=10", "min=0"),
                         ("rss_kib=", "rss_kib=-"), ("decoded_p95=22", "decoded_p95=inf"),
                         ("a" * 64, "b" * 64)):
            self.assertIn(old, viewer)
            with self.subTest(old=old), self.assertRaises(ValueError):
                progress(viewer.replace(old, new), host, "workday")

    def test_later_frame_and_persistent_boundary_differences(self):
        viewer, host = (fixture(side, 7)[:-1] for side in ("viewer", "host"))
        # Carry a marker across two boundaries, catch up twice, then end
        # with two successive nonzero balances. Also check a shorter host log.
        for i, n in enumerate((2, 3, 4, 2, 4, 2, 2)):
            index = next(k for k, row in enumerate(viewer) if row.startswith(f"phase={i} "))
            viewer[index] = viewer[index].replace("decoded_n=2", f"decoded_n={n}")
        result = progress("\n".join(viewer), "\n".join(host), "workday")
        self.assertEqual(result["markers"],
                         dict(intervals=7, accepted=21, decoded=19, unmatched_at_boundary=2,
                              peak_unmatched=2, aligned_boundaries=2, returns_to_zero=2,
                              intervals_since_alignment=2))
        earlier = progress("\n".join(viewer), "\n".join(host[:-1]), "workday")
        self.assertEqual(earlier["markers"]["unmatched_at_boundary"], 1)

    def test_wrong_intermediate_acks_do_not_pass_with_matching_final_totals(self):
        for name in ("accepted", "rejected", "obsolete"):
            viewer, host = (list(rows) for rows in self.pair)
            # Change only the boundary, keep both sequences nondecreasing.
            if name == "accepted":
                host[5] = host[5].replace("accepted=12 ", "accepted=11 ")
            elif name == "rejected":
                viewer[2] = viewer[2].replace("rejected=5 obsolete=5", "rejected=4 obsolete=4")
                host[2] = host[2].replace("obsolete=5", "obsolete=4")
            else:
                host[2] = host[2].replace("obsolete=5", "obsolete=4")
            for fn, cut in ((progress, -1), (check, None)):
                with self.subTest(field=name, fn=fn.__name__), self.assertRaisesRegex(
                        ValueError, f"mismatched {name} count"):
                    fn("\n".join(viewer[:cut]), "\n".join(host[:cut]), "soak")

    def test_cumulative_counts_do_not_wrap_at_the_16_bit_image_tag(self):
        rows = [dict(accepted=396 * (i + 1), rejected=5, obsolete=5, decoded_n=396)
                for i in range(240)]
        rows[165]["decoded_n"] -= 1
        rows[166]["decoded_n"] += 1
        result = marker_balance(rows, rows)
        self.assertEqual((result["accepted"], result["decoded"], result["peak_unmatched"],
                          result["aligned_boundaries"], result["returns_to_zero"]),
                         (95040, 95040, 1, 239, 1))

    def test_workday_requires_its_own_complete_eight_hours(self):
        viewer, host = ("\n".join(fixture(side, 240)) for side in ("viewer", "host"))
        result = check(viewer, host, "workday")
        self.assertEqual((result["fresh"], result["viewer"]["seconds"]), (720, 28800))
        with self.assertRaises(ValueError):
            check(viewer, host, "soak")
        for partial in (viewer.replace("seconds=28800", "seconds=28799"),
                        viewer.replace("phase=239 ", "phase=234 "),
                        viewer.replace("gap_n=81 ", "gap_n=0 ")):
            with self.assertRaises(ValueError):
                check(partial, host, "workday")

    def test_trace_is_independent_of_long_sessions_and_matches_markers(self):
        viewer, host = traced_pair()
        data = check(viewer, host, "trace30")["trace"]
        self.assertEqual(data, dict(sent=45, accepted=45, drawn=30, seen=30,
                                   replaced_count=15, unmatched_count=0, waiting=None,
                                   first_replaced=list(range(2, 30, 3)), first_unmatched=[],
                                   last_sent=45))
        partial = [s.rsplit("\n", 1)[0] for s in (viewer, host)]
        info = progress(*partial, "trace30")
        self.assertEqual((info["status"], info["planned_intervals"]), ("incomplete", 15))
        self.assertNotIn("trace", info)
        with self.assertRaises(ValueError):
            check(*partial, "trace30")
        for mode in ("workday", "soak"):
            with self.assertRaises(ValueError):
                progress(*partial, mode)
            with self.assertRaises(ValueError):
                check(viewer, host, mode)

    def test_trace_distinguishes_unseen_from_superseded_markers(self):
        viewer, host = traced_pair()
        viewer = (viewer.replace("mark=seen id=1 elapsed_ms=105\n", "")
                  .replace("decoded_n=2", "decoded_n=1", 1)
                  .replace("decoded=30 after_recovery=29", "decoded=29 after_recovery=28"))
        data = check(viewer, host, "trace30")
        self.assertEqual(data["trace"]["first_unmatched"], [1])
        self.assertEqual(data["marker_draws"]["drawn_without_match"], 1)
        self.assertEqual(data["markers"]["unmatched_at_boundary"], 16)

    def test_trace_cannot_send_or_accept_during_a_hold(self):
        for side, action in enumerate(("send", "accept")):
            pair = traced_pair()
            lines = pair[side].splitlines()
            resume = next(i for i, row in enumerate(lines) if "_hold=0 " in row)
            self.assertTrue(lines[resume + 1].startswith(f"mark={action} id=16 "))
            lines[resume], lines[resume + 1] = lines[resume + 1], lines[resume]
            pair[side] = "\n".join(lines)
            with self.subTest(side=side), self.assertRaisesRegex(ValueError, "while paused"):
                check(*pair, "trace30")

    def test_trace_rejects_unpaired_reordered_and_late_records(self):
        pair = traced_pair()
        for side, before, after in [
                (0, "mark=seen id=1 ", "mark=seen id=2 "),  # never drawn
                (0, "mark=seen id=1 ", "mark=seen id=3 "),  # duplicate
                (1, "mark=draw id=3 ", "mark=draw id=2 "),  # superseded
                (0, "mark=send id=2 ", "mark=send id=1 "),
                (0, "mark=send id=2 elapsed_ms=102\n", ""),
                (1, "mark=accept id=2 ", "mark=send id=2 "),
                (0, "elapsed_ms=105\n", "elapsed_ms=120500\n"),
                (1, "elapsed_ms=13\n", "elapsed_ms=10\n"),
                (1, "trace=markers phases=15", "trace=markers phases=240"),
                (0, "trace=markers phases=15", ""),
                (0, "id=45 ", "id=65536 "),
                (1, "mark=draw id=45 elapsed_ms=1680015\n", "")]:
            logs = pair.copy()
            self.assertIn(before, logs[side])
            logs[side] = logs[side].replace(before, after)
            with self.subTest(before=before, after=after), self.assertRaises(ValueError):
                check(*logs, "trace30")
        with self.assertRaises(ValueError):
            check(pair[0] + "\nmark=send id=46 elapsed_ms=1800000", pair[1], "trace30")

    def test_missing_recovery_evidence(self):
        for i in (0, 1):
            for start, stop in ((7, 8), (8, 9), (7, 9)):
                rows = [list(log) for log in self.pair]
                del rows[i][start:stop]
                with self.subTest(side=i, deleted=(start, stop)), self.assertRaises(ValueError):
                    check(*("\n".join(log) for log in rows), "soak")
            rows = [list(log) for log in self.pair]
            rows[i].append(rows[i][7])
            with self.assertRaisesRegex(ValueError, "after session end"):
                check(*("\n".join(log) for log in rows), "soak")
            self.run_variant(i, 7, {"utc_ms": -99})
        self.run_variant(0, 7, {"elapsed_ms": -1})
        self.run_variant(0, 7, {"elapsed_ms": 1000})
        self.run_variant(0, 8, {"elapsed_ms": 600500})
        self.run_variant(0, 8, {"elapsed_ms": 900000})
        self.run_variant(0, 8, {"remote_token": 0})
        self.run_variant(0, 7, {"remote_token": 13})

    def test_timing_summary_and_asymmetric_holds(self):
        viewer, host = (list(log) for log in self.pair)
        viewer[-2:-2] = [
            "viewer_hold=1 elapsed_ms=43197000 utc_ms=43200000 remote_token=17",
            "viewer_hold=0 elapsed_ms=43199000 utc_ms=43202000 remote_token=19",
        ]
        viewer.insert(-1, "timeouts=2 recovered=2 longest_hold_ms=2250 "
                      "last_hold_ms=2000 heartbeat_gap_ms=3352")
        result = check("\n".join(viewer), "\n".join(host), "soak")
        self.assertEqual((result["viewer_holds"], result["host_holds"], result["hold_ms"],
                          result["heartbeat_gap_ms"]), (2, 1, [2250, 2000], 3352))
        for key in ("timeouts", "recovered", "longest_hold_ms", "last_hold_ms",
                    "heartbeat_gap_ms"):
            changed = viewer.copy()
            fields = dict(token.split("=") for token in changed[-2].split())
            fields[key] = "-1"
            changed[-2] = " ".join(f"{k}={v}" for k, v in fields.items())
            with self.subTest(key=key), self.assertRaises(ValueError):
                check("\n".join(changed), "\n".join(host), "soak")

    def test_recovery_after_final_interval(self):
        viewer, host = (list(log) for log in self.pair)
        viewer[-1:-1] = [
            "viewer_hold=1 elapsed_ms=43200000 utc_ms=43500000 remote_token=0",
            "viewer_hold=0 elapsed_ms=43202250 utc_ms=43502250 remote_token=43",
        ]
        with self.assertRaisesRegex(ValueError, "after final interval"):
            check("\n".join(viewer), "\n".join(host), "soak")

    def test_bad_interval(self):
        for side, key in enumerate(("decoded", "echo")):
            for field, value in [
                ("total", 999), ("min", 1), ("min", 11), ("windows", 0),
                ("phase", 5), ("count", 100), ("stale", -1), ("accepted", 12),
                ("rejected", 4), ("obsolete", 6), ("pauses", -1), ("cpu_s", "nan"),
                ("seconds", "inf"), ("rss_kib", 0), (key + "_p95", -1),
                (key + "_n", 0), (key + "_peak", "inf"), (key + "_p50", 300),
            ]:
                self.run_variant(side, 6, {field: value})
            self.run_variant(side, 2, {"min": 8})
        for field, value in [("gap_n", 0), ("gap_n", 89), ("gap_peak", "nan"),
                             ("decoded_n", 100), ("decoded_n", 20)]:
            self.run_variant(0, 6, {field: value})

    def test_bad_summary(self):
        for side in (0, 1):
            for field in ("decoded", "fresh", "discarded", "after_recovery",
                          "total", "phases", "done"):
                self.run_variant(side, -1, {field: 1000000})
            logs = ["\n".join(rows) for rows in self.pair]
            logs[side] = logs[side].rsplit("\n", 1)[0]
            with self.assertRaises(ValueError):
                check(*logs, "soak")


if __name__ == "__main__":
    unittest.main()
