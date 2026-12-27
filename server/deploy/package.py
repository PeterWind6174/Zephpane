#!/usr/bin/env python3
"""Build deterministic internal archives from the two isolated, path-remapped release builds."""
import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile
import tomllib

SERVER = Path(__file__).resolve().parents[1]
ROOT = SERVER.parent
CARGO_HOME = ROOT / "build/server-tools"
QA = ROOT / "build/server-qa"
TOOLCHAIN = ROOT / "build/tools/rustup"
ENV = {**os.environ, "CARGO_HOME": str(CARGO_HOME), "RUSTUP_HOME": str(TOOLCHAIN),
       "PATH": str(ROOT / "build/tools/cargo/bin") + os.pathsep + os.environ["PATH"]}
PREFIXES = ("license", "licence", "copying", "notice", "copyright", "unlicense")
LINUX = "x86_64-unknown-linux-musl"
MAC = "aarch64-apple-darwin"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def metadata(target):
    command = ["cargo", "metadata", "--offline", "--locked", "--format-version", "1", "--filter-platform", target]
    return json.loads(subprocess.check_output(command, cwd=SERVER, env=ENV))


def notices(target, files):
    locked = tomllib.loads((SERVER / "Cargo.lock").read_text())["package"]
    hashes = {(pkg["name"], pkg["version"]): pkg["checksum"] for pkg in locked if "checksum" in pkg}
    entries = []
    for package in metadata(target)["packages"]:
        if package["source"] is None:
            continue
        name, version = package["name"], package["version"]
        source = Path(package["manifest_path"]).parent
        documents = [p for p in source.iterdir() if p.is_file() and p.name.lower().startswith(PREFIXES)]
        if not documents:
            raise RuntimeError("No packaged license files for " + name)
        for doc in documents:
            files["notices/" + name + "-" + version + "/" + doc.name] = doc.read_bytes()
        if name == "libsqlite3-sys":
            sqlite = (source / "sqlite3/sqlite3.c").read_bytes()
            files["notices/SQLite-source-header.txt"] = sqlite.split(b"#ifndef SQLITE_AMALGAMATION", 1)[0] + sqlite.split(b"Begin file sqliteInt.h", 1)[1].split(b"#ifndef SQLITEINT_H", 1)[0].split(b"\n", 1)[1]
        entries.append({"name": name, "version": version, "license": package["license"],
                        "repository": package["repository"], "sha256": hashes[(name, version)]})
    files["notices/crates.json"] = json.dumps(entries, indent=2, sort_keys=True).encode()
    rust = TOOLCHAIN / "toolchains/1.100.0-aarch64-apple-darwin/share/doc/rust"
    files["notices/Rust/COPYRIGHT-library.html"] = (rust / "COPYRIGHT-library.html").read_bytes()
    for doc in (rust / "licenses").glob("*.txt"):
        files["notices/Rust/" + doc.name] = doc.read_bytes()
    if target == LINUX:
        libs = CARGO_HOME / "zig-aarch64-macos-0.15.2/lib"
        files["notices/musl/COPYRIGHT"] = (libs / "libc/musl/COPYRIGHT").read_bytes()
        files["notices/libunwind/LICENSE.TXT"] = (libs / "libunwind/LICENSE.TXT").read_bytes()
    return len(entries)


def archive(target, destination):
    binary = QA / "dist-target"
    if target == LINUX:
        binary /= target
    binary /= "release/zephpane-server"
    files = {
        "zephpane-server": binary.read_bytes(),
        "LICENSE": (ROOT / "LICENSES/Apache-2.0.txt").read_bytes(),
    }
    for name in ["README.md", "API.md", "THIRD_PARTY.md", "Cargo.lock", "examples/client.mjs",
                 "deploy/README.md", "deploy/smoke.py", "deploy/nginx.conf.example"]:
        files[name] = (SERVER / name).read_bytes()
    if target == LINUX:
        for name in ["compose.yaml", "compose.turn.yaml", "Dockerfile", "Dockerfile.dockerignore",
                     "setup.py", "diagnose.py", "releases.py", "upgrade.py"]:
            files["deploy/" + name] = (SERVER / "deploy" / name).read_bytes()
        key = (ROOT / "session-core/src/service/release_key.rs").read_text()
        publisher = re.search(r'pub const PUBLISHER: &str = "([A-Za-z0-9_-]{43})";', key)
        if not publisher:
            raise RuntimeError("Missing desktop publisher public key")
        files["deploy/publisher.pub"] = (publisher[1] + "\n").encode()
    count = notices(target, files)
    for name, data in files.items():
        if str(Path.home()).encode() in data or str(ROOT).encode() in data:
            raise RuntimeError("Local path in " + name)
    files["SHA256SUMS"] = "".join(digest(data) + "  " + name + "\n"
                                  for name, data in sorted(files.items())).encode()
    base = "zephpane-server-0.1.0-" + target
    destination.mkdir(mode=0o700, parents=True, exist_ok=True)
    release = destination / (base + ".tar.gz")
    with release.open("wb") as f, gzip.GzipFile(filename="", fileobj=f, mode="wb", mtime=0) as compressed:
        with tarfile.open(fileobj=compressed, mode="w") as tar:
            for name, data in sorted(files.items()):
                entry = tarfile.TarInfo(base + "/" + name)
                entry.mode = 0o755 if name in ("zephpane-server", "deploy/smoke.py", "deploy/setup.py") else 0o644
                entry.size = len(data)
                tar.addfile(entry, io.BytesIO(data))
    with tarfile.open(release) as tar:
        if sorted(tar.getnames()) != sorted(base + "/" + name for name in files):
            raise RuntimeError("Archive manifest differs")
        for name, data in files.items():
            if tar.extractfile(base + "/" + name).read() != data:
                raise RuntimeError("Archive mismatch for " + name)
    print(target, count, "crate license directories,", len(files), "verified archive members")
    print("SHA-256", digest(files["zephpane-server"]), "zephpane-server")
    print("SHA-256", digest(release.read_bytes()), release.name)
    return release


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=QA / "packages")
    options = parser.parse_args()
    for platform in (LINUX, MAC):
        archive(platform, options.output)
