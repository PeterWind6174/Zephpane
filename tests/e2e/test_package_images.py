"""Check that the release gate rejects test-only entry points on either OS."""
import unittest

from check_packages import check_production_image


class ReleaseImageTests(unittest.TestCase):
    def test_release_smoke_modes_and_tray_logging(self):
        check_production_image(b"--smoke\0ZP_QA_TRAY\0" + "--workspace-smoke".encode("utf-16le"))

    def test_fixtures_excluded(self):
        for marker in ("fixtureAX", "ZP_TEST_DOCK_MENU", "ZP_TEST_HOVER_NATIVE",
                       "ZP_ACCOUNT_FIXTURE", "ZP_TEST_AGENT_APPS", "qa-sign-in.once",
                       "ZP_TEST_DESKTOP_WAIT", "ZP_TEST_DESKTOP_FEEDBACK", "--compare-return",
                       "ZP_TEST_DESKTOP_SWITCH", "ZP_TEST_PAIR_WHEEL_STEP_MS",
                       "ZP_TEST_FINDER", "ZP_TEST_FUTURE_FIXTURE",
                       "ZP_TEST_PAIR_RESELECT", "ZP_TEST_OBSERVE_BLUR", "ZP_TEST_OBSERVE_STALL",
                       "qa-exit-", "qa=fields-ready"):
            for encoding in ("ascii", "utf-16le"):
                with self.subTest(marker=marker, encoding=encoding):
                    with self.assertRaisesRegex(ValueError, "test fixture"):
                        check_production_image(b"header\0" + marker.encode(encoding) + b"\0tail")


if __name__ == "__main__":
    unittest.main()
