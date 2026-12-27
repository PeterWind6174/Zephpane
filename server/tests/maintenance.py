"""Isolated operator tests. No installation, real publisher key or network."""
import base64
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import time
from unittest.mock import patch

from cryptography.hazmat.primitives import serialization as ser
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "deploy"))
import releases
import setup


def encode(raw):
    return base64.urlsafe_b64encode(raw).rstrip(b"=").decode()


def denied(command):
    try:
        command()
    except (ValueError, RuntimeError, OSError):
        return
    raise AssertionError("Expected rejection")


with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp).resolve()
    releases.HERE = directory
    signing = Ed25519PrivateKey.generate()
    public = signing.public_key().public_bytes(ser.Encoding.Raw, ser.PublicFormat.Raw)
    (directory / "publisher.pub").write_text(encode(public))
    src, dest = directory / "source", directory / "mirror"

    def stage(build, issued):
        root = src / build
        root.mkdir(parents=True)
        data = dict(v=1, build=build, issued=issued, expires=issued + 300, notes="stable")
        for target in releases.PLATFORMS:
            content = (build + target).encode()
            (root / target).write_bytes(content)
            data[target] = dict(bytes=len(content), sha256=encode(hashlib.sha256(content).digest()))
        raw = json.dumps(data).encode()
        envelope = dict(payload=encode(raw), signature=encode(signing.sign(b"ZP-RELEASE-V1\0" + raw)))
        (src / "stable.json").write_text(json.dumps(envelope))

    def push():
        releases.publish(src, dest, None)

    now = int(time.time())
    stage("phase1-111111111111", now)
    push()
    push()
    old = releases.index(dest)
    stage("phase1-222222222222", now + 2)
    win = src / "phase1-222222222222" / "windows"
    original = win.read_bytes()
    win.write_bytes(b"x" * len(original))
    denied(push)
    assert releases.index(dest) == old and not (dest / win.parent.name).exists()
    win.write_bytes(original)
    push()
    releases.status(dest)
    (src / "stable.json").write_bytes(old)
    denied(push)
    assert releases.index(dest) != old
    assert not releases.cleanup(dest)
    retired = "phase1-111111111111"
    with patch("releases.time.time", return_value=now + 92 * 86400):
        stage("phase1-333333333333", int(time.time()))
        push()
        assert releases.cleanup(dest) == {retired} and (dest / retired).exists()
        denied(lambda: releases.cleanup(dest, win.parent.name))
        extra = dest / retired / "keep"
        extra.touch()
        denied(lambda: releases.cleanup(dest, retired))
        extra.unlink()
        releases.cleanup(dest, retired)
        assert not (dest / retired).exists() and (dest / win.parent.name).is_dir()
    (src / "stable.json").write_bytes(b"{}")
    try:
        push()
    except (RuntimeError, ValueError, KeyError):
        pass
    else:
        raise AssertionError("Accepted empty manifest")
    snapshot = directory / "demo.sqlite"
    snapshot.write_bytes(b"SQLite format 3\0demo")
    snapshot.chmod(0o600)
    assert setup.snapshot_digest(snapshot) == hashlib.sha256(snapshot.read_bytes()).hexdigest()
    snapshot.chmod(0o644)
    denied(lambda: setup.snapshot_digest(snapshot))
    snapshot.chmod(0o600)
    (directory / "link").symlink_to(snapshot)
    denied(lambda: setup.snapshot_digest(directory / "link"))
    print("PASS release publication, stale or damaged package and private snapshot handling")
