#!/usr/bin/env python3
"""Rebuild both local server packages twice and test the exact extracted payload."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

from package import LINUX, MAC, QA, archive


def verify(target, output):
    path = archive(target, output)
    base = path.name.removesuffix(".tar.gz")
    first = path.read_bytes()
    if first != archive(target, output).read_bytes():
        raise RuntimeError("Not reproducible: " + target)
    with tempfile.TemporaryDirectory(dir=QA / "tmp") as directory:
        root = Path(directory) / base
        with tarfile.open(path) as bundle:
            members = bundle.getmembers()
            if (any(not item.isfile() or not item.name.startswith(base + "/") or
                    ".." in Path(item.name).parts for item in members)
                    or len({item.name for item in members}) != len(members)):
                raise RuntimeError("Unexpected archive layout")
            bundle.extractall(directory, filter="data")
        expected = {}
        for row in (root / "SHA256SUMS").read_text().splitlines():
            value, name = row.split("  ", 1)
            if name in expected:
                raise RuntimeError("Duplicate archive item")
            expected[name] = value
        actual = {
            item.relative_to(root).as_posix(): hashlib.sha256(item.read_bytes()).hexdigest()
            for item in root.rglob("*") if item.is_file() and item != root / "SHA256SUMS"
        }
        if expected != actual:
            raise RuntimeError("Archive checksum mismatch")
        print(path.name, len(actual), "verified checksums", flush=True)
        if target == MAC:
            binary = root / "zephpane-server"
            subprocess.run(["codesign", "--verify", "--strict", binary], check=True)
            subprocess.run([sys.executable, "-B", root / "deploy/smoke.py",
                            binary, "--workdir", directory], cwd=directory, check=True, timeout=90)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=QA / "packages")
    options = parser.parse_args()
    (QA / "tmp").mkdir(parents=True, exist_ok=True)
    for platform in (MAC, LINUX):
        verify(platform, options.output)
    print("Successful byte-identical repeat and extraction")
