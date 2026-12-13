import unittest

from analyze_windows import check_continuity
from check_trial import native_windows, verify_load_sample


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
