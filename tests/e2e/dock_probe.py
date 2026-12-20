"""Run the foreground-only Dock probe as a Launch Services application."""

import pathlib
import plistlib
import shutil
import subprocess
import sys
import tempfile


def main(executable):
    # A command-line process cannot rely on NSApp.activate winning focus
    # from the current foreground application. Use the same .app entry as
    # the real per-application Dock agents. Other fixtures stay headless.
    with tempfile.TemporaryDirectory(prefix="zp-dock-") as directory:
        root = pathlib.Path(directory)
        app = root / "ZephpaneFixtureAgent.app"
        contents = app / "Contents"
        binary = contents / "MacOS" / "ZephpaneFixtureAgent"
        binary.parent.mkdir(parents=True)
        shutil.copy2(executable, binary)
        (contents / "Info.plist").write_bytes(plistlib.dumps({
            "CFBundleIdentifier": "org.zephpane.fixture.dock",
            "CFBundleExecutable": binary.name,
            "CFBundleName": binary.name,
            "CFBundlePackageType": "APPL",
            "CFBundleVersion": "1",
        }))
        subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", app],
                       check=True, timeout=10)
        log = root / "probe.log"
        log.touch()
        # open -W only reports launch success. Require the agent's exact
        # completion record, emitted after all checks and window cleanup.
        try:
            subprocess.run(["/usr/bin/open", "-W", "-n", "--stderr", log,
                            app, "--args", "--dock-probe"], check=True, timeout=15)
        finally:
            result = log.read_text(encoding="utf-8", errors="replace")
            sys.stderr.write(result)
        if "dock duplicate=2 selected=1 cycle=2 stale=2 local=1 modal=1 watch=1" not in result.splitlines():
            raise SystemExit("Dock probe did not finish all checks")


if __name__ == "__main__":
    main(sys.argv[1])
