"""Fetch the exact Phase 1 WebRTC archive into the developer's build directory."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import zipfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("platform", choices=("mac-arm64", "win-x64"))
parser.add_argument("directory", type=Path)
args = parser.parse_args()
tag = "webrtc-51ef663"
hashes = {
    "mac-arm64": "f9be49b9fee9cd1588da8a40c85bda21f5ea49c4ed82662dc889b1c919569a08",
    "win-x64": "0a56a5c91b3b7b4222082b8a09388d16a802cde22d67295beb24c55700755b30",
}
args.directory.mkdir(parents=True, exist_ok=True)
archive = args.directory / f"webrtc-{args.platform}-release.zip"
if not archive.exists():
    url = f"https://github.com/livekit/rust-sdks/releases/download/{tag}/{archive.name}"
    subprocess.run(["curl", "-fLsS", "--retry", "2", url, "-o", str(archive)], check=True)
with archive.open("rb") as stream:
    if hashlib.file_digest(stream, "sha256").hexdigest() != hashes[args.platform]:
        raise SystemExit(f"SHA-256 mismatch: {archive}")
with zipfile.ZipFile(archive) as zipped:
    zipped.extractall(args.directory)
print(args.directory / f"{args.platform}-release")
