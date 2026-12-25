"""Build, archive or atomically switch the fixed local Zephpane development app."""
import argparse
import ctypes
import fcntl
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / "build/fixed"
ARCHIVE = ROOT / "rollback"
APP = Path.home() / "Applications/Zephpane.app"
ZIP = "Zephpane-mac-arm64.zip"
CODE = "/usr/bin/codesign"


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
    check((folder / "SHA256SUMS").read_text().strip() == f"{fingerprint(file)}  {ZIP}",
          "Archive checksum mismatch: " + version)
    return file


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
    parser.add_argument("action", choices=("prepare", "archive", "switch", "status"))
    parser.add_argument("version", nargs="?", type=build_id)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/round5-mac")
    parser.add_argument("--helpers", action="store_true",
                        help="Also verify installed window helper profiles and signatures during status")
    args = parser.parse_args()
    check(not args.helpers or args.action == "status", "--helpers requires status")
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
        for folder in sorted(ARCHIVE.glob("phase1-*")):
            print("Available:", checked_archive(folder.name))
        if args.helpers:
            helper_status(APP, cert, installed, ARCHIVE / "agents.json")
    else:
        check(args.version, "Specify the build ID")
        (save if args.action == "archive" else switch)(args.version, cert)


if __name__ == "__main__":
    main()
