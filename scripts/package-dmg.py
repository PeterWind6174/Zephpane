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

退出正在使用的 Zephpane，将 Zephpane.app 拖到「应用程序」，
从「应用程序」打开。想保留旧版时，请先将它移到另一个文件夹。
{zh}。如果系统阻止打开，请保留提示并反馈。

結束使用中的 Zephpane，將 Zephpane.app 拖至「應用程式」後開啟。
想保留舊版時，請先將舊版移至其他資料夾。
{tw}。若系統阻止開啟，請保留提示並回報。

Quit Zephpane. Move the previous app to another folder if you want to
keep it. Drag Zephpane.app to Applications, then open it from there.
{en}. If macOS blocks it, keep the warning and report it.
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
        (source / "Applications").symlink_to("/Applications")
        signature = subprocess.check_output(
            ["/usr/bin/codesign", "-dv", "--verbose=2", app], stderr=subprocess.STDOUT, text=True)
        if "Authority=Apple Development:" in signature:
            notes = ("此内测版使用 Apple 开发签名，未公证",
                     "此測試版使用 Apple 開發簽署，未公證",
                     "This local build uses an Apple Development signature without notarization")
        elif "Signature=adhoc" in signature:
            notes = ("此内测版使用本地临时签名", "此測試版使用本機臨時簽署",
                     "This local build has an ad hoc signature")
        else:
            notes = ("请核对包的来源与签名", "請核對套件來源與簽署",
                     "Verify the source and signature before opening")
        notice = NOTICE.format(version=version, zh=notes[0], tw=notes[1], en=notes[2])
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
        identity = os.environ.get("ZP_CODESIGN_IDENTITY")
        if identity and identity != "-":
            run("/usr/bin/codesign", "--sign", identity, "--timestamp=none", output)
            run("/usr/bin/codesign", "--verify", "--strict", output)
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
                if (os.readlink(mount / "Applications") != "/Applications" or
                        verify(mount / app.name) != original or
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
