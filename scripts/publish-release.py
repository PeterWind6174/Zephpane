#!/usr/bin/env python3
"""Build a private, signed, static update channel. Never uploads anything."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives import serialization as ser

ROOT = Path(__file__).resolve().parents[1]
TRUST = ROOT / "session-core/src/service/release_key.rs"
DOMAIN = b"ZP-RELEASE-V1\0"


def token(data):
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode("ascii")


def init(path):
    if TRUST.exists() or path.exists() or path.is_symlink():
        raise SystemExit("Trust already provisioned. Never rotate a deployed publisher in place.")
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    key = Ed25519PrivateKey.generate()
    with os.fdopen(os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600), "wb") as out:
        out.write(key.private_bytes(ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()))
    with TRUST.open("x", encoding="utf-8") as f:
        f.write("// Public verification key only. Keep the publisher key offline.\n")
        f.write(f'pub const PUBLISHER: &str = "{token(key.public_key().public_bytes_raw())}";\n')
        f.write(f'pub const EARLIEST: i64 = {int(time.time())};\n')


def file_digest(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest


def check_server(path):
    prefix = path.name.removesuffix(".tar.gz") + "/"
    hashes = {}
    with tarfile.open(path, mode="r:gz") as archive:
        for member in archive:
            name = member.name.removeprefix(prefix)
            if (name == member.name or name in hashes or not member.isfile() or
                    any(part in ("", ".", "..") for part in name.split("/"))):
                raise SystemExit("Invalid server archive member")
            with archive.extractfile(member) as item:
                hashes[name] = hashlib.sha256(item.read()).hexdigest()
        supplied = archive.extractfile(prefix + "SHA256SUMS").read()
        del hashes["SHA256SUMS"]
        expected = "".join(f"{digest}  {name}\n" for name, digest in sorted(hashes.items())).encode()
        if expected != supplied or "zephpane-server" not in hashes:
            raise SystemExit(f"Check server contents: {path.name}")
        if "linux" in prefix:
            key = archive.extractfile(prefix + "deploy/publisher.pub").read().decode().strip()
            if not re.fullmatch(r"[A-Za-z0-9_-]{43}", key) or f'"{key}"' not in TRUST.read_text():
                raise SystemExit("Incorrect publisher key in Linux distribution")
        return hashes["deploy/README.md"]


def seal(folder):
    """Check one assembled delivery without publishing it or needing the signing key."""
    build = folder.name
    if folder.is_symlink() or not re.fullmatch("phase1-[0-9a-f]{12}", build):
        raise SystemExit("Select a release directory")
    mac = folder / "mac/Zephpane.app"
    names = [f"mac/Zephpane-{build}-mac-arm64.dmg", "mac/Zephpane-mac-arm64.zip",
             f"windows/ZephpaneSetup-{build}.exe", f"windows/ZephpaneUninstall-{build}.exe",
             f"windows/Zephpane-{build}-win-x64.zip", "server/README.md"]
    for target in ["aarch64-apple-darwin", "x86_64-unknown-linux-musl"]:
        matches = list((folder / "server").glob(f"zephpane-server-*-{target}.tar.gz"))
        if len(matches) != 1:
            raise SystemExit(f"Expected one server package for {target}")
        names.append("server/" + matches[0].name)
    for name in names:
        path = folder / name
        if path.is_symlink() or path.parent.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise SystemExit(f"Missing or unsafe artifact: {name}")
    if mac.is_symlink() or (mac / "Contents/Resources/WindowHelpers.json").exists():
        raise SystemExit("The fixed development application cannot be distributed")
    subprocess.run([sys.executable, "-B", ROOT / "tests/e2e/check_packages.py",
                    folder, "--inspect-release"], check=True)
    subprocess.run(["/usr/bin/codesign", "--verify", "--deep", "--strict", mac], check=True)
    subprocess.run(["/usr/bin/hdiutil", "verify", "-quiet", folder / names[0]], check=True)
    with zipfile.ZipFile(folder / names[1]) as z:
        # ditto adds AppleDouble metadata. Compare all application code,
        # resources, signatures and framework symlinks to the signed bundle.
        bundle = {p.relative_to(mac.parent).as_posix(): p for p in mac.rglob("*")
                  if p.is_symlink() or p.is_file()}
        for entry in z.infolist():
            if entry.is_dir() or Path(entry.filename).name.startswith("._"):
                continue
            p = bundle.pop(entry.filename, None)
            mode = entry.external_attr >> 16
            if not p or p.is_symlink() != stat.S_ISLNK(mode):
                raise SystemExit(f"Unexpected ZIP entry: {entry.filename}")
            expected = os.fsencode(os.readlink(p)) if p.is_symlink() else p.read_bytes()
            if (z.read(entry) != expected or
                    (not p.is_symlink() and (mode ^ p.stat().st_mode) & 0o111)):
                raise SystemExit(f"Mac application and ZIP differ: {entry.filename}")
        if bundle:
            raise SystemExit(f"Missing ZIP entry: {next(iter(bundle))}")
        if (mac / "Contents/Resources/ZephpaneVersion").read_text().strip() != build:
            raise SystemExit("Wrong Mac version")
    for name in names[-2:]:
        if check_server(folder / name) != file_digest(folder / "server/README.md").hexdigest():
            raise SystemExit(f"Server guide mismatch: {name}")
    sums = "".join(f"{file_digest(folder / name).hexdigest()}  {name}\n" for name in names)
    output = folder / "SHA256SUMS"
    if output.is_symlink() or (output.exists() and output.read_text() != sums):
        raise SystemExit("The existing checksums differ. Refusing to replace them.")
    if not output.exists():
        with output.open("x", encoding="ascii") as stream:
            stream.write(sums)
    print(build, "sealed", len(names), "artifacts")


def verify_links(folder):
    """Check the release users can actually reach after the guides are updated."""
    current = folder.name
    if (not re.fullmatch(r"phase1-[0-9a-f]{12}", current) or
            folder.resolve() != (ROOT / "dist" / current).resolve() or folder.is_symlink()):
        raise SystemExit("Select the installed dist/<build> folder")
    listed = {line[66:] for line in (folder / "SHA256SUMS").read_text().splitlines()
              if re.fullmatch(r"[a-f0-9]{64}  [a-zA-Z0-9_./-]+", line)}
    if len(listed) != 8:
        raise SystemExit("Missing or malformed checksums")
    previous = set()
    for name in ("README.md", "docs/25-release-tryout.md"):
        document = ROOT / name
        found = set()
        for target in re.findall(r"\]\(((?:\.\./)?dist/[^)]+)\)", document.read_text()):
            match = re.fullmatch(r"(?:\.\./)?dist/(phase1-[0-9a-f]{12})/(.*)", target)
            if not match:
                raise SystemExit(f"Invalid download link in {name}: {target}")
            build, rel = match.groups()
            path = document.parent / target
            # Only a directory link may point at an older rollback build.
            if (not path.exists() or path.is_symlink() or
                    path.resolve() != (ROOT / "dist" / build / rel).absolute() or
                    (rel and (build != current or rel not in listed | {"SHA256SUMS", "mac/Zephpane.app"}))):
                raise SystemExit(f"Missing or stale download in {name}: {target}")
            if build != current:
                previous.add(build)
            else:
                found.add(rel)
        required = {"", "SHA256SUMS"} | {p for p in listed if p.startswith("windows/") or p.endswith(".dmg")}
        if name == "README.md":
            required |= {"mac/Zephpane.app", "mac/Zephpane-mac-arm64.zip"}
            required |= {p for p in listed if p.endswith("-linux-musl.tar.gz")}
        if required - found:
            raise SystemExit(f"Missing links in {name}: {sorted(required - found)}")
    if len(previous) > 1:
        raise SystemExit("Guides point at different rollback builds")
    print(current, "download links verified in README and tryout guide")


def publish(key_path, folder, output, notes):
    if not re.fullmatch("phase1-[0-9a-f]{12}", folder.name):
        raise SystemExit("Select the release folder, not a platform subfolder.")
    if not (folder / "SHA256SUMS").is_file():
        raise SystemExit("Seal this delivery before staging it.")
    seal(folder)
    if key_path.is_symlink() or key_path.stat().st_mode & 0o077:
        raise SystemExit("Publisher key must be private (0600).")
    key = ser.load_pem_private_key(key_path.read_bytes(), password=None)
    if not isinstance(key, Ed25519PrivateKey) or (
        f'"{token(key.public_key().public_bytes_raw())}"' not in TRUST.read_text()
    ):
        raise SystemExit("Selected key does not match this source tree.")
    notes = notes.strip()
    if not notes or len(notes.encode()) > 4096 or "\x00" in notes:
        raise SystemExit("Release notes must be 1–4096 UTF-8 bytes.")
    build = folder.name
    when = int(time.time())
    channel = output / "stable.json"
    output.mkdir(parents=True, exist_ok=True)
    if channel.exists():
        old = json.loads(channel.read_bytes())
        data = base64.urlsafe_b64decode(old["payload"] + "==")
        key.public_key().verify(base64.urlsafe_b64decode(old["signature"] + "=="), DOMAIN + data)
        if when <= json.loads(data)["issued"]:
            raise SystemExit("Channel clock did not advance.")
    manifest = dict(v=1, build=build, issued=when, expires=when+90*86400, notes=notes)
    # Mac and Windows ship the same protocol constants from session-core.
    # Pre-range archives can still be sealed and used as rollback packages.
    caps = folder / "mac/Zephpane.app/Contents/Resources/ZephpaneProtocol"
    if caps.is_file():
        first, last = map(int, caps.read_text().split())
        if not 1 <= first <= last <= 65535:
            raise SystemExit("Invalid release protocol range.")
        manifest.update(protoMin=first, protoMax=last)
    sums = (folder / "SHA256SUMS").read_text().splitlines()
    paths = {"mac": "mac/Zephpane-mac-arm64.zip",
             "windows": f"windows/ZephpaneSetup-{build}.exe"}
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        staging = Path(tmp) / build
        staging.mkdir()
        for platform, name in paths.items():
            source = folder / name
            if source.is_symlink() or not source.is_file() or not (0 < source.stat().st_size <= 1 << 30):
                raise SystemExit("Invalid update size or file type.")
            target = staging / platform
            shutil.copyfile(source, target)
            digest = file_digest(target)
            if sums.count(f"{digest.hexdigest()}  {name}") != 1:
                raise SystemExit(f"Package differs from SHA256SUMS: {name}")
            manifest[platform] = dict(bytes=target.stat().st_size, sha256=token(digest.digest()))
        raw = json.dumps(manifest, ensure_ascii=False, separators=(",", ":")).encode()
        signed = dict(payload=token(raw), signature=token(key.sign(DOMAIN + raw)))
        index = Path(tmp) / "stable.json"
        index.write_text(json.dumps(signed, separators=(",", ":")) + "\n")
        if (output / build).exists():
            # Renew the validity of exactly the same artifacts only.
            import filecmp
            for platform in paths:
                if not filecmp.cmp(output / build / platform, staging / platform, shallow=False):
                    raise SystemExit("Refusing to replace a previously published build.")
        else:
            staging.rename(output / build)
        index.replace(channel)
    print(build, "verified and staged locally in", output)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--key", type=Path, default=ROOT / "rollback/release-signing.pem")
    actions = ap.add_subparsers(dest="action", required=True)
    actions.add_parser("init")
    actions.add_parser("seal").add_argument("folder", type=Path)
    actions.add_parser("links").add_argument("folder", type=Path)
    stable = actions.add_parser("stage")
    stable.add_argument("folder", type=Path)
    stable.add_argument("output", type=Path)
    stable.add_argument("--notes", required=True)
    opts = ap.parse_args()
    if opts.action == "init":
        init(opts.key)
    elif opts.action == "seal":
        seal(opts.folder)
    elif opts.action == "links":
        verify_links(opts.folder)
    else:
        publish(opts.key, opts.folder, opts.output, opts.notes)
