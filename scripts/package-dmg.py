"""Make a verified read-only trial image from a sealed Mac app. No installation."""
import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import re
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
DISK = "/usr/sbin/diskutil"
HDI = "/usr/bin/hdiutil"
NOTICE = """Zephpane   {version}   ·   Mac arm64

请先核对包的来源与校验值。退出正在使用的版本后，把 Zephpane.app
复制到新的版本目录后打开。请保留原版本，避免覆盖当前正在使用的应用。
这是本地临时签名的内测包。系统若阻止打开，请保留提示并反馈。

請先核對套件來源與校驗值。結束目前版本後，把 Zephpane.app
拷貝到新的版本資料夾再開啟。請保留原版本，避免覆寫使用中的程式。
這是本機臨時簽署的內測套件。若系統阻止開啟，請保留提示並回報。

Verify the source and checksum. Quit the running version first.
Copy Zephpane.app to a new version folder before opening it. Keep the
previous version. This private test build has an ad hoc signature.
If macOS blocks it, keep the warning and report it.
"""


def run(*args):
    subprocess.run(args, check=True)


def checksum(path):
    with path.open("rb") as file:
        h = hashlib.sha256()
        for part in iter(lambda: file.read(1024 * 1024), b""):
            h.update(part)
    return h.hexdigest()


def verify(app):
    run("/usr/bin/codesign", "--verify", "--deep", "--strict", app)
    with (app / "Contents/Info.plist").open("rb") as file:
        if plistlib.load(file).get("CFBundleIdentifier") != "org.zephpane.viewer":
            raise ValueError("Wrong viewer")
    return checksum(app / "Contents/MacOS/Zephpane")


def package(version):
    if not re.fullmatch(r"phase1-[a-f0-9]{12}", version):
        raise ValueError("Use the build ID printed by the viewer")
    folder = ROOT / "dist" / version / "mac"
    app = folder / "Zephpane.app"
    image = folder / f"Zephpane-{version}-mac-arm64.dmg"
    if image.exists() or image.is_symlink():
        raise FileExistsError(image)
    original = verify(app)
    text = subprocess.check_output([app / "Contents/MacOS/Zephpane", "--version"], text=True)
    if not text.startswith(f"Zephpane {version} / Qt "):
        raise ValueError("The app and requested build do not match")
    with tempfile.TemporaryDirectory(prefix="dmg-", dir=ROOT / "build") as tmp:
        source = Path(tmp) / "payload"
        source.mkdir()
        run("/usr/bin/ditto", app, source / app.name)
        notice = NOTICE.format(version=version)
        (source / "Read me.txt").write_text(notice, encoding="utf-8")
        output = Path(tmp) / "candidate.dmg"
        volume = "Zephpane " + version
        help_text = subprocess.run([DISK, "image", "create", "from", "--help"],
                                   capture_output=True, text=True)
        if "--volumeName" in help_text.stdout + help_text.stderr:
            run(DISK, "image", "create", "from", "--format", "UDZO",
                "--volumeName", volume, source, output)
        else:
            run(HDI, "create", "-format", "UDZO", "-fs", "HFS+",
                "-volname", volume, "-srcfolder", source, output)
        run(HDI, "verify", output)
        # Keep the mount point outside TemporaryDirectory. A failed unmount
        # must never cause recursive cleanup to walk a mounted volume.
        mount = Path(tempfile.mkdtemp(prefix="check-dmg-", dir=ROOT / "build"))
        try:
            run(HDI, "attach", "-readonly", "-nobrowse", "-noautoopen",
                "-mountpoint", mount, output)
            if not mount.is_mount():
                raise RuntimeError("The trial image did not mount at the requested path")
            try:
                if (verify(mount / app.name) != original or
                        (mount / "Read me.txt").read_text(encoding="utf-8") != notice):
                    raise ValueError("Mounted contents do not match")
            finally:
                # Never pass a normal workspace directory to diskutil.
                # The image may have already been ejected during verification.
                if mount.is_mount():
                    run(DISK, "eject", mount)
        finally:
            if mount.exists() and not mount.is_mount():
                mount.rmdir()
        # Publish without replacing an existing release.
        os.link(output, image)
    print(checksum(image), image.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    package(parser.parse_args().version)
