"""Run the Mac shortcut and Qt file-open path without a production identity.

Requires an unlocked Aqua session. Uses a new bundle inside the test build
directory, a test-only handler ID and the viewer_test temporary preferences.
"""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile


def main(build):
    bundle_id = "org.zephpane.qa.finder"
    build = Path(build).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="finder-", dir=build) as tmp:
        bundle = Path(tmp) / "FinderProbe.app"
        content = bundle / "Contents"
        binary = content / "MacOS"
        binary.mkdir(parents=True)
        info = plistlib.loads((build / "Zephpane.app/Contents/Info.plist").read_bytes())
        info.update(CFBundleIdentifier=bundle_id, CFBundleName="FinderProbe",
                    CFBundleExecutable="FinderProbe", LSUIElement=True)
        info.pop("CFBundleIconFile", None)
        for kind in info["CFBundleDocumentTypes"]:
            kind["LSHandlerRank"] = "None"
        (content / "Info.plist").write_bytes(plistlib.dumps(info))
        shutil.copy2(build / "viewer_test", binary / "FinderProbe")
        shutil.copy2(build / "ZephpaneFixtureShortcut", binary / "ZephpaneShortcut")
        subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", bundle],
                       check=True, timeout=20)
        subprocess.run(["/usr/bin/codesign", "--verify", "--strict", bundle],
                       check=True, timeout=20)
        env = dict(os.environ, QT_QPA_PLATFORM="cocoa", QT_QUICK_BACKEND="software",
                   ZP_TEST_FINDER="1")
        env.pop("ZP_TEST_FILES", None)
        subprocess.run([binary / "FinderProbe", "transferCenter"], env=env,
                       check=True, timeout=100)


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "build/prep-mac")
