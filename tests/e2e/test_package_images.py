"""Check that the release gate rejects test-only entry points on either OS."""
from pathlib import Path
import plistlib
import tempfile
import unittest
import zipfile

from check_packages import check_production_image, inspect


class ReleaseImageTests(unittest.TestCase):
    def test_release_smoke_modes_and_tray_logging(self):
        check_production_image(b"--smoke\0ZP_QA_TRAY\0" + "--workspace-smoke".encode("utf-16le"))

    def test_embedded_start_menu(self):
        build = "phase1-000000000001"
        contents = "Zephpane.app/Contents/"
        helper = contents + "Helpers/ZephpaneStart.app/Contents/"

        def archive(path, bundle_id="org.zephpane.start", image=b"start", extra=False):
            with zipfile.ZipFile(path, "w") as z:
                def executable(name, data):
                    entry = zipfile.ZipInfo(name)
                    entry.external_attr = 0o100755 << 16
                    z.writestr(entry, data)

                z.writestr(contents + "Info.plist", plistlib.dumps(
                    {"CFBundleIdentifier": "org.zephpane.viewer"}))
                for name in ("Zephpane", "ZephpaneAgent", "ZephpaneShortcut"):
                    executable(contents + "MacOS/" + name, build.encode())
                for name in ("Apache-2.0.txt", "PolyForm-Noncommercial-1.0.0.txt",
                             "Cargo-dependencies.txt", "LICENSE", "THIRD_PARTY.md",
                             "WebRTC.md", "Rust-library.html", "Qt-LICENSE.txt", "Qt-Copyright.txt"):
                    z.writestr(contents + "Resources/Notices/" + name, b"license")
                if bundle_id is not None:
                    z.writestr(helper + "Info.plist", plistlib.dumps({
                        "CFBundleIdentifier": bundle_id, "CFBundleExecutable": "ZephpaneStart"}))
                    executable(helper + "MacOS/ZephpaneStart", image)
                if extra:
                    executable(contents + "Helpers/Other.app/Contents/MacOS/Other", b"extra")

        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "test.zip"
            for case in ({"image": b"ZP_TEST_MENU"}, {"bundle_id": "wrong"}, {"extra": True}):
                with self.subTest(case=case):
                    archive(path, **case)
                    with self.assertRaises(ValueError):
                        inspect(path, build, True)
            archive(path)
            inspect(path, build, True)
            archive(path, bundle_id=None)
            inspect(path, build, True)  # Legacy signed rollback archives still verify.
            with self.assertRaisesRegex(ValueError, "missing Start"):
                inspect(path, build, True, require_start=True)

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
