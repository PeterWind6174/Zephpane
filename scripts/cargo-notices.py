"""Generate notices from a locked cargo vendor --versioned-dirs tree."""
import argparse
import hashlib
import json
from pathlib import Path
import tomllib


def notices(lock, vendor):
    copies = {}
    lines = ["Rust dependencies included in this lockfile (all targets)", ""]
    for package in tomllib.loads(lock.read_text())["package"]:
        if "source" not in package:
            continue
        name, version = package["name"], package["version"]
        directory = vendor / f"{name}-{version}"
        sums = json.loads((directory / ".cargo-checksum.json").read_text())
        meta = tomllib.loads((directory / "Cargo.toml").read_text())["package"]
        if (name, version, package["checksum"]) != (meta["name"], meta["version"], sums["package"]):
            raise ValueError(f"Source mismatch for {name}")
        files = sorted(p for p in directory.iterdir() if p.is_file() and
                       p.name.upper().startswith(("LICENSE", "COPYRIGHT", "NOTICE")))
        if not files and name == "r-efi":
            # This UEFI-only dependency publishes authors and SPDX in the archive.
            files = [directory / "AUTHORS"]
        if not files:
            raise ValueError(f"Check license for {name}")
        lines += [f'{name} {version}   {meta["license"]}',
                  f"https://crates.io/crates/{name}/{version}",
                  f'SHA256 {package["checksum"]}']
        for path in files:
            if hashlib.sha256(path.read_bytes()).hexdigest() != sums["files"][path.name]:
                raise ValueError(f"File mismatch for {path}")
            content = "\n".join(line.rstrip() for line in path.read_text(encoding="utf-8").strip().splitlines())
            lines.append(f"  {path.name} [{copies.setdefault(content, len(copies)+1)}]")
        lines.append("")
    for text, ref in copies.items():
        lines += [f"======== [{ref}] ========", text, ""]
    return "\n".join(lines)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vendor", type=Path)
    parser.add_argument("--lock", type=Path, default=Path("Cargo.lock"))
    parser.add_argument("--out", type=Path, default=Path("LICENSES/Cargo-dependencies.txt"))
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    result = notices(args.lock, args.vendor)
    if args.check:
        if result != args.out.read_text(encoding="utf-8"):
            raise SystemExit("Dependency notices are out of date.")
    else:
        args.out.write_text(result, encoding="utf-8", newline="\n")
