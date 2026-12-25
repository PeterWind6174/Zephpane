"""Check the two endpoint archives before producing an isolated trial manifest."""
import argparse
import hashlib
import io
from pathlib import Path
import plistlib
import re
import stat
import subprocess
import tempfile
import unicodedata
import zipfile


def require(check, message):
    if not check:
        raise ValueError(message)


# Both platforms can link the same parts of the app into a test runner.
# Reject the runner and the private sign-in / forced-exit fixture even when
# the app name and embedded build ID are correct. These markers are compiled
# as C strings, Qt literals or Windows wide strings, depending on the target.
TEST_MARKERS = (
    # This namespace belongs exclusively to fixture binaries. Include
    # future tests without a separate list for each new environment flag.
    "fixturePointer", "fixtureAX", "ZP_AX_TEST", "ZP_TEST_", "--compare-return",
    "ZP_ACCOUNT_FIXTURE",
    "qa-sign-in.once", "qa-exit-", "qa=fields-ready",
)


def check_production_image(image):
    for marker in TEST_MARKERS:
        for encoding in ("ascii", "utf-16le"):
            require(marker.encode(encoding) not in image, f"test fixture in release: {marker}")


def check_start_menu(bundle, prefix, required):
    """Only legacy, pre-menu archives may omit this embedded application."""
    helpers = prefix + "Helpers/"
    root = "ZephpaneStart.app/Contents/"
    executable = root + "MacOS/ZephpaneStart"
    metadata = root + "Info.plist"
    entries = {item.filename[len(helpers):] for item in bundle.infolist()
               if item.filename.startswith(helpers) and not item.is_dir()}
    if not entries:
        require(not required, "missing Start menu helper")
        return
    allowed = {metadata, executable, root + "_CodeSignature/CodeResources"}
    # ditto writes AppleDouble metadata alongside sealed files and directories.
    paths = allowed | {str(parent) for name in allowed for parent in Path(name).parents
                       if str(parent) != "."}
    allowed.update(str(Path(name).with_name("._" + Path(name).name)) for name in paths)
    require({metadata, executable} <= entries <= allowed, "unexpected Mac helper")
    manifest = plistlib.loads(bundle.read(helpers + metadata))
    require(manifest.get("CFBundleIdentifier") == "org.zephpane.start" and
            manifest.get("CFBundleExecutable") == "ZephpaneStart", "Start menu identity")
    entry = bundle.getinfo(helpers + executable)
    require(entry.file_size and (entry.external_attr >> 16) & 0o111, "non-executable Start menu")
    check_production_image(bundle.read(entry))


def inspect(zip_path, build, mac, *, require_start=False, clean=False):
    with zipfile.ZipFile(zip_path) as bundle:
        items = bundle.infolist()
        require(1 <= len(items) <= 3000, "entry count")
        require(sum(item.file_size for item in items) < 1024 ** 3, "unpacked size")
        seen, links = set(), set()
        for item in items:
            name = item.filename.rstrip("/")
            parts = name.split("/")
            require(item.filename == item.orig_filename and not item.flag_bits & 1, "entry")
            require(all(p and p not in (".", "..") and not p.endswith((" ", ".")) for p in parts)
                    and not any(c in name for c in "\\:") and name.isprintable(), "invalid path")
            normalized = unicodedata.normalize("NFC", name).casefold()
            require(normalized not in seen, "duplicate entry")
            seen.add(normalized)
            if mac:
                require(parts[0] == "Zephpane.app", "unexpected bundle")
            kind = stat.S_IFMT(item.external_attr >> 16)
            if kind == stat.S_IFLNK:
                require(mac and "/Contents/Frameworks/" in name, "unexpected link")
                target = bundle.read(item).decode("utf-8")
                require(all(s and s not in (".", "..") for s in target.split("/"))
                        and not any(c in target for c in "\\:"), "external link")
                links.add(normalized + "/")
            else:
                require(kind in (0, stat.S_IFREG, stat.S_IFDIR), "special file")
            require(not any(part.casefold() in
                    {"device-id.txt", "host-last.log", ".env", "exchange", "setup.key",
                     "agent-allow.txt", "service.sqlite", ".git"} for part in parts),
                    "local user data in archive")
        require(not any(path.startswith(link) for path in seen for link in links),
                "entry below a symbolic link")
        require(bundle.testzip() is None, "archive CRC")
        notices = {"Apache-2.0.txt", "PolyForm-Noncommercial-1.0.0.txt",
                   "Cargo-dependencies.txt", "LICENSE", "THIRD_PARTY.md",
                   "WebRTC.md", "Rust-library.html"}
        if mac:
            prefix = "Zephpane.app/Contents/"
            manifest = plistlib.loads(bundle.read(prefix + "Info.plist"))
            require(manifest["CFBundleIdentifier"] == "org.zephpane.viewer", "Mac identity")
            check_start_menu(bundle, prefix, require_start)
            executables = {"Zephpane", "ZephpaneAgent", "ZephpaneShortcut"}
            folder = prefix + "MacOS/"
            names = {item.filename.removeprefix(folder) for item in items
                     if item.filename.startswith(folder) and not item.is_dir()}
            require(names <= executables | {"._" + name for name in executables},
                    "unexpected Mac executable")
            for exe in sorted(executables):
                entry = bundle.getinfo(prefix + "MacOS/" + exe)
                require((entry.external_attr >> 16) & 0o111, "non-executable helper")
                check_production_image(bundle.read(entry))
            for n in notices | {"Qt-LICENSE.txt", "Qt-Copyright.txt"}:
                require(bundle.getinfo(prefix + "Resources/Notices/" + n).file_size, "notice")
            binary = prefix + "MacOS/Zephpane"
        else:
            allow = {"ZephpaneHost.exe", "blacklist.txt", "Start-Host.cmd"}
            if not clean and any(i.filename.startswith("fixtures/") for i in items):
                # Pre-installer rollback archives included the four sample documents.
                allow.update({"fixtures/A/Sample.txt", "fixtures/B/Sample.txt",
                              "fixtures/layout.html", "fixtures/performance.html"})
            binary = "ZephpaneHost.exe"
            host_image = bundle.read(binary)
            check_production_image(host_image)
            if "--workspace-smoke".encode("utf-16le") in host_image:
                runtime = Path(__file__).resolve().parents[2] / "scripts/qt-windows-6.11.1.sha256"
                for line in runtime.read_text(encoding="ascii").splitlines():
                    digest, path = line.split("  ", 1)
                    require(path not in allow and re.fullmatch("[0-9a-f]{64}", digest),
                            "invalid Qt runtime manifest")
                    require(hashlib.sha256(bundle.read(path)).hexdigest() == digest,
                            f"unexpected runtime file {path}")
                    allow.add(path)
                require({"qt.conf", "Qt6Core.dll", "platforms/qwindows.dll",
                         "platforms/qoffscreen.dll"} <= allow, "missing Qt platform")
            # PowerShell can include a directory entry for a QML module
            # containing only submodules. Require a real, allowlisted child.
            expected = allow | {"Notices/" + n for n in notices}
            for info in items:
                if info.is_dir():
                    require(not info.file_size and any(
                        name.startswith(info.filename) for name in expected
                    ), "unneeded directory in Windows package")
            require({i.filename for i in items if not i.is_dir()} == expected,
                    "Windows entries or notices differ from expected set")
            require(bundle.read("blacklist.txt").decode("utf-8-sig").strip() ==
                    "# One application ID or executable name per line.", "user rules")
        require(build.encode("ascii") in bundle.read(binary), "build ID does not match executable")
        print(zip_path.name, "files", len(items), "links", len(links), "CRC and version verified")


def inspect_setup(path, portable, build):
    with zipfile.ZipFile(path) as z, zipfile.ZipFile(portable) as app:
        items = z.infolist()
        names = {i.filename for i in items if not i.is_dir()}
        require(len(items) < 1500 and sum(i.file_size for i in items) < 1024 ** 3,
                "installer size")
        require(len({i.filename.casefold() for i in items}) == len(items),
                "duplicated installer entry")
        require(not any((i.external_attr >> 16) & 0o170000 == 0o120000 for i in items),
                "linked installer entry")
        manifest = z.read("service.sha256")
        lines = manifest.decode("ascii").splitlines()
        require(lines[:2] == ["org.zephpane.service/1", build], "service build")
        setup = z.read("Setup-ZephpaneService.ps1").decode("utf-8-sig")
        helpers = {"Manage-ZephpaneService.ps1", "Uninstall-ZephpaneService.cmd"}
        for item in helpers | {"service.sha256"}:
            require(hashlib.sha256(z.read(item)).hexdigest() in setup.lower(),
                    f"unbound setup component {item}")
        require(build in setup, "setup build")
        payload = {i.filename for i in app.infolist() if not i.is_dir()}
        payload -= {"Start-Host.cmd", "blacklist.txt"}
        payload.add("ZephpaneService.exe")
        expected = helpers | {"service.sha256", "Install-ZephpaneService.cmd",
                              "Setup-ZephpaneService.ps1", "Read me.txt"}
        expected.update("payload/" + name for name in payload)
        require(names == expected and len(lines) == len(payload) + 2, "installer inventory")
        for i in items:
            if i.is_dir():
                require(not i.file_size and any(p.startswith(i.filename) for p in expected),
                        "foreign installer directory")
        for line in lines[2:]:
            digest, name = line.split("  ", 1)
            require(name in payload, "unknown or duplicate payload")
            payload.remove(name)
            data = z.read("payload/" + name)
            require(hashlib.sha256(data).hexdigest() == digest, "payload mismatch")
            if name == "ZephpaneService.exe":
                require(build.encode() in data, "service version")
            else:
                require(data == app.read(name), f"unequal Windows builds for {name}")
        require(not payload and z.testzip() is None, "incomplete installer")
        print(path.name, "same host and runtime, service, installer and CRC verified")


def setup_payload(exe, build):
    """Read the csc embedded resource in place, without running a Windows program."""
    require(0 < exe.stat().st_size < 512 * 1024**2, "installer size")
    image = exe.read_bytes()
    require(image.startswith(b"MZ") and b"payload.zip" in image, "setup executable")
    require(build.encode("utf-16le") in image, "setup executable build")
    # .NET manifest resources carry a little-endian byte count before the ZIP.
    for item in re.finditer(b"PK\x03\x04", image):
        at = item.start()
        size = int.from_bytes(image[at-4:at], "little")
        if not (22 < size <= len(image) - at and image[at+size-22:at+size-18] == b"PK\x05\x06"):
            continue
        archive = image[at:at+size]
        digest = hashlib.sha256(archive).hexdigest().upper().encode("utf-16le")
        require(digest in image[:at] or digest in image[at+size:], "embedded archive digest")
        resource = io.BytesIO(archive)
        resource.name = exe.name
        return resource
    raise ValueError("missing embedded installer archive")


def inspect_uninstaller(path, manager, build):
    require(0 < path.stat().st_size < 16 * 1024**2, "uninstaller size")
    image = path.read_bytes()
    require(image.startswith(b"MZ") and b"manager.ps1" in image and b"payload.zip" not in image,
            "uninstaller executable")
    require(build.encode("utf-16le") in image, "uninstaller build")
    expected = hashlib.sha256(manager).hexdigest().upper().encode("utf-16le")
    resource = len(manager).to_bytes(4, "little") + manager
    require(resource in image and expected in image, "uninstaller differs from the installation helper")
    print(path.name, "standalone uninstaller version, manager and digest verified")


def inspect_release(root):
    build = root.name
    require(re.fullmatch(r"phase1-[a-f0-9]{12}", build), "release folder")
    win = root / f"windows/Zephpane-{build}-win-x64.zip"
    inspect(root / "mac/Zephpane-mac-arm64.zip", build, True, require_start=True)
    inspect(win, build, False, clean=True)
    exe = root / f"windows/ZephpaneSetup-{build}.exe"
    legacy = root / f"windows/Zephpane-{build}-setup-win-x64.zip"
    if exe.exists():
        with setup_payload(exe, build) as archive:
            inspect_setup(archive, win, build)
            # Earlier releases shipped only the setup wizard.
            remove = root / f"windows/ZephpaneUninstall-{build}.exe"
            if remove.exists():
                with zipfile.ZipFile(archive) as z:
                    inspect_uninstaller(remove, z.read("Manage-ZephpaneService.ps1"), build)
    else:
        inspect_setup(legacy, win, build)


def run(*args, expect=True):
    p = subprocess.run(args, text=True, capture_output=True)
    require((p.returncode == 0) == expect, f"unexpected exit {p.returncode}: {p.stderr[:300]}")
    return p.stdout


def check(directory, checker, seal, key):
    root = Path(directory).resolve()
    build = root.name
    require(re.fullmatch(r"phase1-[a-f0-9]{12}", build), "release folder")
    mac = root / "mac/Zephpane-mac-arm64.zip"
    win = root / f"windows/Zephpane-{build}-win-x64.zip"
    inspect(mac, build, True, require_start=seal)
    inspect(win, build, False)
    if seal:
        result = run(checker, "trial-seal", root, build)
        print(result.strip(), flush=True)
        key = result.strip().split("=")[-1]
    require(re.fullmatch(r"[0-9a-f]{64}", key), "missing pinned trial key")
    run(checker, "verify-all", root, build, key)
    run(checker, "verify-all", root, build, "0" * 64, expect=False)
    run(checker, "verify-all", root, "phase1-ffffffffffff", key, expect=False)
    with tempfile.TemporaryDirectory(prefix="test-stage-", dir=root.parent) as name:
        parent = Path(name)
        run(checker, "stage", root, build, key, parent)
        version = parent / build
        require((version / "READY").read_text().splitlines()[0] == build, "no ready marker")
        original = version / "payload/Zephpane.app/Contents/MacOS/Zephpane"
        require(run(original, "--version").startswith("Zephpane " + build + " "), "wrong package")
        digest = hashlib.sha256(original.read_bytes()).digest()
        run(checker, "stage", root, build, key, parent, expect=False)
        require(hashlib.sha256(original.read_bytes()).digest() == digest, "previous binary changed")
        bad = parent / "tampered"
        (bad / "mac").mkdir(parents=True)
        for metadata in ("trial.sha256", "trial.sig"):
            (bad / metadata).write_bytes((root / metadata).read_bytes())
        (bad / "mac" / mac.name).write_bytes(mac.read_bytes() + b"changed")
        run(checker, "stage", bad, build, key, bad, expect=False)
        require(not (bad / build).exists(), "damaged payload reached disk")
    print("verify-all=ok wrong-key=blocked wrong-build=blocked overwrite=blocked tamper=blocked")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("checker", type=Path, nargs="?")
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--trial-seal", action="store_true")
    action.add_argument("--public-key")
    action.add_argument("--inspect-release", action="store_true")
    args = parser.parse_args()
    if args.inspect_release:
        inspect_release(args.directory.resolve())
    elif args.checker:
        check(args.directory, args.checker.resolve(), args.trial_seal, args.public_key)
    else:
        parser.error("A checker is required to verify or seal a trial.")
