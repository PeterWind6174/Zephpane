import unittest

from analyze_windows import check_continuity, check_sample_order, check_switch_commands
from check_trial import burst_evidence, native_windows, verify_load_sample


class WindowLoadEvidenceTest(unittest.TestCase):
    settings = "QINFO  : ViewerTests::livePreparation() load-fixture 3bf290e1 smooth auto\n"
    fixture = "\r\n".join([
        "load_fixture=ready windows=9 token=3bf290e1",
        *(f"sheet={i} painted=115 tick={3600 if i < 3 else 0}" for i in range(8, -1, -1)),
        "load_fixture=closed", "",
    ])

    def test_match(self):
        record = native_windows(self.settings, self.fixture)
        self.assertEqual(record, dict(quality="smooth", codec="auto", paints=[115] * 9))
        self.assertNotIn("3bf290e1", str(record))

    def test_distinguish_runs(self):
        for settings in ("", self.settings * 2,
                         self.settings.replace("3bf290e1", "3bf290e2"),
                         self.settings.replace("auto", "ignored")):
            with self.subTest(settings=settings), self.assertRaises(ValueError):
                native_windows(settings, self.fixture)

    def test_incomplete(self):
        for old, new in (("=closed", "=interrupted"), ("sheet=4", "sheet=5"),
                         ("painted=115", "painted=0"), ("windows=9", "windows=7"),
                         ("tick=3600", "tick=9"), ("tick=0", "tick=120"),
                         ("sheet=3", "sheet=3 painted=1 tick=0\r\nsheet=3")):
            with self.subTest(change=new), self.assertRaises(ValueError):
                native_windows(self.settings, self.fixture.replace(old, new, 1))

    def test_samples(self):
        rows = [dict(index=i, source=i + 2) for i in range(3)]
        data = dict(hostCpu=30, macCpu=12, rows=rows, streams=3, fps=60)
        verify_load_sample(data, [2, 3, 4], "smooth")
        for change in [dict(fps=30), dict(macCpu=-1), dict(streams=2),
                       dict(rows=rows[:2]), dict(rows=rows[:2] + [rows[1]]),
                       dict(rows=[dict(r, label="private") for r in rows])]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                verify_load_sample({**data, **change}, [2, 3, 4], "smooth")

    @staticmethod
    def switch_log(count):
        mac, host = [f"load-burst-plan {count}"], []
        ids = list(range(1, 10))
        for n in range(count):
            tracks = []
            for offset, source in enumerate([10, *ids]):
                track = n * 10 + offset + 1
                tracks.append(f"{source}/{track}")
                mac.append(f"metric=geometry_to_layer_ms id={source} track={track} ms=49.36")
                host.append(f"source={source} track={track} geometry=2 rect=0,0,12,34")
            mac += [f"load-burst {n} 800", f"load-tracks {n} " + " ".join(tracks)]
        return "\n".join(mac), "\r\n".join(host), ["1"] * (2 * count + 1), ids

    def test_switches(self):
        for count in (8, 50):
            evidence = burst_evidence(*self.switch_log(count))
            self.assertEqual(evidence["fresh_tracks"], 10 * count)
            self.assertEqual(evidence["restart_ms"], [800] * count)
        old = "\n".join(f"load-burst {n} 1200" for n in range(8))
        self.assertEqual(burst_evidence(old, "", ["1"] * 17, []),
                         dict(restart_ms=[1200] * 8))
        self.assertEqual(burst_evidence("", "", ["1"], []), {})

    def test_switch_corruption(self):
        mac, host, results, ids = self.switch_log(50)
        for old, new in (("plan 50", "plan 8"), ("plan 50", "plan 49"),
                         ("load-burst 3 ", "load-burst 2 "),
                         ("load-tracks 9 ", "load-tracks 8 "),
                         ("10/11", "10/1"), ("1/12 2/13", "2/13 1/12"),
                         ("7/498", "7/499"), ("9/500", "9/500 extra"),
                         ("9/500", "9/490"), ("load-burst-plan 50", "")):
            with self.subTest(change=old), self.assertRaises(ValueError):
                burst_evidence(mac.replace(old, new, 1), host, results, ids)
        for lines, source, modes in (
                (mac, host, results[:-1]), (mac, host, results[:-1] + ["0"]),
                (mac, host.replace("track=88 ", "track=978 "), results),
                (mac.replace("track=391 ms", "track=392 ms"), host, results),
                (mac + "\nmetric=geometry_to_layer_ms id=2 track=3 ms=53.00", host, results),
                (mac, host.rsplit("\n", 1)[0], results),
                (mac.rsplit("\n", 2)[0], host, results[:-2]),
                (mac + "\nload-burst 50 x", host, results)):
            with self.assertRaises(ValueError):
                burst_evidence(lines, source, modes, ids)

    def test_first_frame_belongs_to_timed_switch(self):
        mac, host, modes, ids = self.switch_log(8)
        frame = "metric=geometry_to_layer_ms id=2 track=3 ms=49.36"
        late = mac.replace(frame + "\n", "").replace("load-burst 0 800", "load-burst 0 800\n" + frame)
        events = mac.splitlines()
        # Move the record of the first ten tracks into the second round.
        events.insert(22, events.pop(12))
        for damaged in (late, "\n".join(events), mac.replace("load-burst 0 800", "load-burst 0 0")):
            with self.assertRaises(ValueError):
                burst_evidence(damaged, host, modes, ids)
        lines = host.splitlines()
        for damaged in (lines + [lines[3]], [lines[1], lines[0], *lines[2:]],
                        lines[:9] + [lines[10], lines[9]] + lines[11:]):
            with self.assertRaises(ValueError):
                burst_evidence(mac, "\r\n".join(damaged), modes, ids)

    def test_sample_order(self):
        result = {str(n): dict(samples=2, elapsed_ms=30500) for n in (9, 3, 1)}
        rows = [dict(count=n, elapsedMs=t) for n in (9, 3, 1) for t in (0, 30500)]
        check_sample_order(rows, result)
        for change in (dict(count=8), dict(count=3), dict(elapsedMs=-2),
                       dict(elapsedMs=0), dict(elapsedMs=True), dict(elapsedMs=30501)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                check_sample_order([rows[0], {**rows[1], **change}, *rows[2:]], result)

    def test_switch_commands(self):
        mac, host = [], ["consent=pending", "peer=verified", "grants=15", "consent=approved"]

        def send(action, src, epoch, ok=1):
            op = len(host)
            host.append(f"op={op} source={src} geom=2 action={action} ok={ok} target={src} epoch={epoch}")
            if action == "activate":
                mac.append(f"confirmed_activation op={op} id={src} key=1 active=1")

        ids = list(range(1, 10))
        for epoch in (30, 31, 32):
            send("mode", 0, epoch)
        send("pulse", 0, 32, 0)
        send("visibility", 10, 32, 0)
        send("resize", 1, 32)
        for source in [1, 2, 3, 1, 2, 1, 2, 3] * 2 + [1] * 6:
            send("activate", source, 32)
        host.append("stop=viewer-quit")
        mac, host = "\n".join(mac), "\r\n".join(host)
        summary = check_switch_commands(mac, host, ids, 1)
        self.assertEqual(summary["accepted"], dict(mode=3, resize=1, activate=22))
        self.assertEqual(summary["rejected_after_switch"], dict(pulse=1, visibility=1))
        for bad in (mac.split("\n", 1)[1], mac + "\n" + mac.splitlines()[0],
                    mac.replace("key=1", "key=0", 1), mac.replace("active=1", "active=0", 1),
                    mac.replace("id=2", "id=3", 1)):
            with self.assertRaises(ValueError):
                check_switch_commands(bad, host, ids, 1)
        for old, new in (("epoch=31", "epoch=30"), ("grants=15", "grants=127\ngrants=15"),
                         ("action=resize ok=1", "action=resize ok=0"),
                         ("action=activate ok=1 target=2", "action=activate ok=1 target=1"),
                         ("action=activate ok=1", "action=down ok=1"),
                         ("action=pulse ok=0", "action=pulse ok=1"),
                         ("stop=viewer-quit", "input-version=5\nstop=viewer-quit"),
                         ("stop=viewer-quit", "stop=viewer-quit\nsource=2 track=6 geometry=1 ")):
            with self.subTest(change=new), self.assertRaises(ValueError):
                check_switch_commands(mac, host.replace(old, new, 1), ids, 1)

    def test_continuous(self):
        ok = dict(controlTimeouts=0, waitingForReply=False)
        good = dict(pausesOver500Ms=0)
        sections = [dict(windows=[good] * 3 + [{}])]
        check_continuity([ok], "", "input-version=4 link=0", sections)
        for samples, mac, host in (
                ([], "", ""), ([{}], "", ""), ([dict(ok, controlTimeouts=1)], "", ""),
                ([ok, dict(ok, waitingForReply=True)], "", ""),
                ([ok], "viewer input waiting for link true", ""),
                ([ok], "", "input-version=4 paused=1 manual=0 link=1 activity=none")):
            with self.subTest(samples=samples, mac=mac, host=host), self.assertRaises(ValueError):
                check_continuity(samples, mac, host, sections)
        sections.append(dict(windows=[good, good, dict(pausesOver500Ms=1)]))
        with self.assertRaises(ValueError):
            check_continuity([ok], "", "", sections)


if __name__ == "__main__":
    unittest.main()
