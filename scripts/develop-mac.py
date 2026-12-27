"""Build, archive or atomically switch the fixed local Zephpane development app."""
import argparse
import base64
import ctypes
import fcntl
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / "build/fixed"
ARCHIVE = ROOT / "rollback"
APP = Path.home() / "Applications/Zephpane.app"
ZIP = "Zephpane-mac-arm64.zip"
CODE = "/usr/bin/codesign"
STABLE = ARCHIVE / "stable.json"


def check(condition, message):
    if not condition:
        raise SystemExit(message)


def build_id(value):
    check(re.fullmatch(r"phase1-[a-f0-9]{12}", value), "Invalid build ID")
    return value


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def fingerprint(file):
    with file.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify(app, cert):
    check(not app.is_symlink() and app.is_dir(), "Unexpected application path")
    requirement = f'identifier "org.zephpane.viewer" and anchor apple generic and certificate leaf = H"{cert}"'
    run(CODE, "--verify", "--deep", "--strict", "-R=" + requirement, app)
    version = output(app / "Contents/MacOS/Zephpane", "--version").split()
    check(len(version) >= 2 and version[0] == "Zephpane", "Unexpected viewer")
    return build_id(version[1])


def helper_status(app, cert, version, profile):
    """Compare local enrollment with the installed bundle, never with OS consent."""
    contents = app / "Contents"
    manifest = contents / "Resources/WindowHelpers.json"
    for path in (profile, manifest):
        check(path.is_file() and not path.is_symlink(), "Missing helper list: " + str(path))
    expected = json.loads(profile.read_text())
    packaged = json.loads(manifest.read_text())
    check(isinstance(expected, dict) and isinstance(packaged, list) and
          all(isinstance(k, str) and re.fullmatch("[0-9a-f]{32}", k)
              for k in [*expected, *packaged]) and len(set(packaged)) == len(packaged),
          "Invalid helper list")
    extra = set(packaged) - expected.keys()
    missing = expected.keys() - set(packaged)
    changed = set()
    for key in sorted(expected.keys() & set(packaged)):
        bundle = contents / "Helpers" / f"Zephpane-{key}.app"
        check(bundle.is_dir() and not bundle.is_symlink(), "Missing helper: " + key[:8])
        identifier = "org.zephpane.agent." + key
        rule = f'identifier "{identifier}" and anchor apple generic and certificate leaf = H"{cert}"'
        run(CODE, "--verify", "--strict", "-R=" + rule, bundle)
        info = plistlib.loads((bundle / "Contents/Info.plist").read_bytes())
        label = plistlib.loads((bundle / "Contents/Resources/Base.lproj/InfoPlist.strings").read_bytes())
        if (info.get("CFBundleIdentifier") != identifier or info.get("ZephpaneBuildID") != version or
                info.get("LSUIElement", False) != expected[key].get("accessory", False) or
                label.get("CFBundleDisplayName") != expected[key]["name"]):
            changed.add(key)
    for label, keys in (("Missing", missing), ("Changed", changed), ("Older enrollment", extra)):
        if keys:
            print(label + ":", " ".join(key[:8] for key in sorted(keys)))
    print(f"Matching signed window helpers: {len(expected) - len(missing) - len(changed)}/{len(expected)}"
          " (does not check Computer Use consent)")
    check(not (missing or changed or extra), "Window helper profiles differ. Existing archives are unchanged.")


def checked_archive(version):
    folder = ARCHIVE / build_id(version)
    file = folder / ZIP
    check(file.is_file() and not file.is_symlink() and not folder.is_symlink(),
          "Missing rollback archive: " + version)
    sums = folder / "SHA256SUMS"
    check(not sums.is_symlink() and sums.is_file() and
          sums.read_text().strip() == f"{fingerprint(file)}  {ZIP}",
          "Archive checksum mismatch: " + version)
    return file


def stable_record(version):
    archive = checked_archive(version)
    release = ROOT / "dist" / version
    manifest = release / "SHA256SUMS"
    check(not release.is_symlink() and not manifest.is_symlink() and manifest.is_file(),
          "Missing paired release checksums")
    checksums = manifest.read_text().splitlines()
    result = {"build": version, "development": fingerprint(archive)}
    for relative in ("mac/" + ZIP, f"windows/ZephpaneSetup-{version}.exe"):
        item = release / relative
        check(not item.parent.is_symlink() and not item.is_symlink() and item.is_file(),
              "Missing matching distribution file: " + relative)
        digest = fingerprint(item)
        check(checksums.count(f"{digest}  {relative}") == 1, "Bad checksum: " + relative)
        result[relative] = digest
    return result


def pin_stable(version, cert):
    record = stable_record(version)
    with tempfile.TemporaryDirectory(dir=CACHE) as scratch:
        run("/usr/bin/ditto", "-x", "-k", checked_archive(version), scratch)
        bundle = Path(scratch) / APP.name
        check(verify(bundle, cert) == version, "Unexpected archived version")
        helper_status(bundle, cert, version, ARCHIVE / "agents.json")
    with tempfile.TemporaryDirectory(dir=ARCHIVE) as scratch:
        marker = Path(scratch) / STABLE.name
        marker.write_text(json.dumps(record, indent=2) + "\n")
        marker.replace(STABLE)
    print("Stable pair:", version)


def stable_build():
    check(STABLE.is_file() and not STABLE.is_symlink(), "Pin a tested release first")
    saved = json.loads(STABLE.read_text())
    check(isinstance(saved, dict) and isinstance(saved.get("build"), str), "Invalid stable record")
    check(stable_record(saved["build"]) == saved, "The pinned release has changed")
    return saved["build"]


def checked_distribution(version, cert):
    """Retire only complete output of our normal distribution script."""
    release = ROOT / "dist" / version
    if not release.exists() and not release.is_symlink():
        return None
    contents = {
        "mac": {ZIP, f"Zephpane-{version}-mac-arm64.dmg"},
        "windows": {f"Zephpane-{version}-win-x64.zip", f"ZephpaneSetup-{version}.exe",
                    f"ZephpaneUninstall-{version}.exe"},
        "server": {"README.md", "zephpane-server-0.1.0-aarch64-apple-darwin.tar.gz",
                   "zephpane-server-0.1.0-x86_64-unknown-linux-musl.tar.gz"},
    }
    check(not release.is_symlink() and {p.name for p in release.iterdir()} ==
          {*contents, "SHA256SUMS"}, "Unexpected release contents: " + version)
    sums = release / "SHA256SUMS"
    check(not sums.is_symlink() and sums.is_file(), "Missing release manifest")
    lines = sums.read_text().splitlines()
    for platform, files in contents.items():
        folder = release / platform
        extra = {"Zephpane.app"} if platform == "mac" else set()
        check(not folder.is_symlink() and {p.name for p in folder.iterdir()} == files | extra,
              "Unexpected files in " + str(folder))
        for name in files:
            file = folder / name
            check(not file.is_symlink() and file.is_file() and
                  f"{fingerprint(file)}  {platform}/{name}" in lines, "Modified file: " + str(file))
    bundle = release / "mac/Zephpane.app"
    check(not bundle.is_symlink() and bundle.is_dir() and
          (bundle / "Contents/Resources/ZephpaneVersion").read_text().strip() == version,
          "Unexpected Mac bundle")
    run(CODE, "--verify", "--deep", "--strict", "-R=" +
        f'identifier "org.zephpane.viewer" and anchor apple generic and certificate leaf = H"{cert}"', bundle)
    return release


def checked_upload(stage, version, release, installed):
    """Optional local stage only. The installed copy and the index must both survive."""
    root = stage.absolute()
    check(root.is_relative_to(ROOT / "build") and root == root.resolve() and
          root.name == "releases" and root.is_dir(), "Use a local build/.../releases directory")
    index = root / "stable.json"
    check(not index.is_symlink() and index.is_file() and 0 < index.stat().st_size <= 16384,
          "Missing local channel index")
    # This is a veto only, not a source of either a path or deletion authority.
    # The upload copies must independently match the already checked distribution.
    try:
        payload = json.loads(base64.urlsafe_b64decode(json.loads(index.read_bytes())["payload"] + "=="))
        check(payload["build"] == installed, "The local channel is not on the installed build")
    except (KeyError, TypeError, ValueError) as error:
        raise SystemExit("Unreadable local channel index") from error
    folder = root / build_id(version)
    if not folder.exists() and not folder.is_symlink():
        return None
    check(version != installed and release and folder.is_dir() and not folder.is_symlink() and
          {p.name for p in folder.iterdir()} == {"mac", "windows"}, "Unexpected upload: " + version)
    for name, source in (("mac", release / "mac" / ZIP),
                         ("windows", release / "windows" / f"ZephpaneSetup-{version}.exe")):
        copy = folder / name
        check(not copy.is_symlink() and copy.is_file() and copy.stat().st_nlink == 1 and
              fingerprint(copy) == fingerprint(source), "Modified upload: " + str(copy))
    return folder


def retire(versions, cert, apply, stage=None):
    check(not (ROOT / "dist").is_symlink(), "Unexpected distribution root")
    installed = verify(APP, cert)
    stable = stable_build()
    check(installed != stable, "Switch back to the development build before retiring versions")
    current = checked_archive(installed)
    stable_record(installed)
    print("Keeping installed and stable:", installed, stable)
    plan = []
    for version in dict.fromkeys(versions):
        check(version not in (installed, stable, "phase1-7fb30e09244c", "phase1-5b274cf47025"),
              "Protected build: " + version)
        archive = checked_archive(version)
        check(archive.stat().st_mtime_ns < current.stat().st_mtime_ns, "Not older: " + version)
        check({p.name for p in archive.parent.iterdir()} == {ZIP, "SHA256SUMS"},
              "Unexpected rollback contents: " + version)
        release = checked_distribution(version, cert)
        if stage is not None:
            upload = checked_upload(stage, version, release, installed)
            if upload:
                plan.append(upload)
        if release:
            plan.append(release)
        plan.append(archive.parent)
    # Finish checking the entire batch first. No globbing or implicit "all".
    for path in plan:
        print("Remove:" if apply else "Would remove:", path.relative_to(ROOT))
    if apply:
        for path in plan:
            shutil.rmtree(path)


def save(version, cert):
    source = CACHE / version / ZIP
    if (ARCHIVE / version).exists():
        check(fingerprint(checked_archive(version)) == fingerprint(source),
              "A different archive already exists. Preserving it.")
        return
    with tempfile.TemporaryDirectory(dir=CACHE) as scratch:
        run("/usr/bin/ditto", "-x", "-k", source, scratch)
        check(verify(Path(scratch) / APP.name, cert) == version, "Wrong build")
    with tempfile.TemporaryDirectory(dir=ARCHIVE) as temp:
        folder = Path(temp) / version
        folder.mkdir()
        # The immutable signed zip is stored once, before the first installation.
        run("/usr/bin/ditto", source, folder / ZIP)
        (folder / "SHA256SUMS").write_text(f"{fingerprint(source)}  {ZIP}\n")
        folder.rename(ARCHIVE / version)
    checked_archive(version)
    source.unlink()
    print("Archived", version)


def swap(new, current):
    # Darwin RENAME_SWAP keeps the old bundle at the staging name until validation.
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.renamex_np(os.fsencode(new), os.fsencode(current), 0x00000002):
        err = ctypes.get_errno()
        raise OSError(err, os.strerror(err))


def switch(version, cert):
    archive = checked_archive(version)
    APP.parent.mkdir(exist_ok=True)
    check(not APP.is_symlink(), "Refusing to replace a symlink")
    with tempfile.TemporaryDirectory(prefix=".zephpane-", dir=APP.parent) as temp:
        incoming = Path(temp) / APP.name
        run("/usr/bin/ditto", "-x", "-k", archive, temp)
        check(verify(incoming, cert) == version, "Wrong signed build")
        old = verify(APP, cert) if APP.exists() else None
        if old:
            checked_archive(old)
        processes = output("/bin/ps", "-A", "-o", "comm=").splitlines()
        check(not any(Path(p.strip()).name in ("Zephpane", "ZephpaneStart", "ZephpaneAgent", "ZephpaneShortcut")
                      for p in processes), "Quit Zephpane before switching builds")
        if old:
            swap(incoming, APP)
        else:
            incoming.rename(APP)
        try:
            check(verify(APP, cert) == version, "Post-install verification failed")
        except BaseException:
            if old:
                swap(incoming, APP)
            else:
                APP.rename(incoming)
            raise
    print(f"{old or 'first install'} -> {version}: {APP}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("prepare", "archive", "switch", "status", "pin-stable", "retire"))
    parser.add_argument("version", nargs="?", type=build_id)
    parser.add_argument("additional", nargs="*", type=build_id, help="More builds to retire")
    parser.add_argument("--apply", action="store_true", help="Actually remove the named old builds")
    parser.add_argument("--staging", type=Path, metavar="build/releases",
                        help="Also retire identical local upload copies from this release channel")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/round5-mac")
    parser.add_argument("--helpers", action="store_true",
                        help="Also verify installed window helper profiles and signatures during status")
    parser.add_argument("--stable", action="store_true", help="Switch to the last pinned matching release")
    args = parser.parse_args()
    check(args.action == "retire" or not (args.apply or args.additional or args.staging),
          "Use retire to remove named builds")
    check(args.action != "retire" or args.version, "Specify at least one build to retire")
    check(not args.helpers or args.action == "status", "--helpers requires status")
    check(not args.stable or (args.action == "switch" and not args.version),
          "Use switch --stable without a build ID")
    os.umask(0o077)
    os.chdir(ROOT)
    CACHE.mkdir(parents=True, exist_ok=True)
    ARCHIVE.mkdir(exist_ok=True)
    check(not ARCHIVE.is_symlink(), "Unexpected archive path")
    lock = (ARCHIVE / "lock").open("a")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        raise SystemExit("Another development build or switch is in progress")
    # Keep the enrollment and certificate pin when the build cache is removed.
    pin = ARCHIVE / "identity"
    if not pin.exists() and args.action == "prepare":
        check(not APP.exists() and not any(ARCHIVE.glob("phase1-*")),
              "Restore rollback/identity before preparing another build")
        found = re.findall(r'\) ([A-Fa-f0-9]{40}) "Apple Development:',
                           output("/usr/bin/security", "find-identity", "-v", "-p", "codesigning"))
        check(len(found) == 1, "Select one Apple Development certificate in rollback/identity")
        pin.write_text(found[0] + "\n")
    check(pin.is_file() and not pin.is_symlink(), "No pinned development identity")
    cert = pin.read_text().strip()
    check(re.fullmatch("[a-fA-F0-9]{40}", cert), "Missing certificate fingerprint")
    if args.action == "prepare":
        profile = ARCHIVE / "agents.json"
        if not profile.exists() and not APP.exists() and not any(ARCHIVE.glob("phase1-*")):
            profile.write_text("{}\n")
        check(profile.is_file() and not profile.is_symlink(), "Restore rollback/agents.json first")
        env = dict(os.environ, ZP_CODESIGN_IDENTITY=cert)
        tools = ROOT / "build/tools"
        if (tools / "cargo/bin/cargo").exists():
            env.update(CARGO_HOME=str(tools / "cargo"), RUSTUP_HOME=str(tools / "rustup"),
                       PATH=str(tools / "cargo/bin") + os.pathsep + env["PATH"])
        run("cmake", "--build", args.build_dir, "--target", "Zephpane", env=env)
        version = build_id((args.build_dir / "build-id.txt").read_text().strip())
        if (ARCHIVE / version).exists():
            checked_archive(version)
            print("Already archived", version)
            return
        run("scripts/package-mac.sh", args.build_dir, "--development", env=env)
        save(version, cert)
    elif args.action == "status":
        installed = verify(APP, cert) if APP.exists() else "none"
        print("Installed:", installed)
        print("Stable pair:", stable_build() if STABLE.exists() else "not pinned")
        for folder in sorted(ARCHIVE.glob("phase1-*")):
            print("Available:", checked_archive(folder.name))
        if args.helpers:
            helper_status(APP, cert, installed, ARCHIVE / "agents.json")
    elif args.action == "retire":
        retire([args.version, *args.additional], cert, args.apply, args.staging)
    elif args.stable:
        switch(stable_build(), cert)
    elif args.action == "pin-stable":
        check(args.version, "Specify the tested build ID")
        pin_stable(args.version, cert)
    else:
        check(args.version, "Specify the build ID")
        (save if args.action == "archive" else switch)(args.version, cert)


if __name__ == "__main__":
    main()
