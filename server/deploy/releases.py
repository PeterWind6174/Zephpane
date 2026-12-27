"""Install a signed desktop release into a private, static Nginx mirror."""
import base64
from contextlib import contextmanager
import datetime
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import tempfile
import time

from diagnose import require

HERE = Path(__file__).resolve().parent
PLATFORMS = ("mac", "windows")


def decode(value, size=None):
    require(isinstance(value, str) and re.fullmatch(r"[A-Za-z0-9_-]+", value),
            "更新清单编码无效")
    data = base64.urlsafe_b64decode(value + "=" * (-len(value) % 4))
    require(size is None or len(data) == size, "更新字段长度不符")
    return data


def manifest(raw, current=True):
    try:
        from cryptography.exceptions import InvalidSignature
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey
    except ImportError as err:
        raise RuntimeError("镜像管理需要 python3-cryptography，其他部署命令不需要") from err
    require(0 < len(raw) <= 16384, "清单过大或为空")
    envelope = json.loads(raw)
    require(isinstance(envelope, dict), "更新清单格式无效")
    payload = decode(envelope["payload"])
    # Only read the key from the installed, trusted service package. The
    # incoming directory is never a trust source and contains no private key.
    public = (HERE / "publisher.pub").read_text().strip()
    pinned = Ed25519PublicKey.from_public_bytes(decode(public, 32))
    try:
        pinned.verify(decode(envelope["signature"], 64), b"ZP-RELEASE-V1\0" + payload)
    except InvalidSignature as err:
        raise RuntimeError("发行签名不匹配，保留当前版本") from err
    data = json.loads(payload)
    require(isinstance(data, dict) and data["v"] == 1 and
            re.fullmatch(r"phase1-[0-9a-f]{12}", str(data["build"])), "不支持的发行格式")
    require(type(data["issued"]) is int and type(data["expires"]) is int and
            0 < data["expires"] - data["issued"] <= 90 * 86400, "清单有效期无效")
    if "protoMin" in data or "protoMax" in data:
        require(type(data.get("protoMin")) is int and type(data.get("protoMax")) is int and
                1 <= data["protoMin"] <= data["protoMax"] <= 65535, "发行协议范围无效")
    if current:
        require(data["issued"] <= time.time() + 300 and data["expires"] > time.time(),
                "发行清单已过期或本机时间错误")
    for platform in PLATFORMS:
        item = data[platform]
        require(type(item["bytes"]) is int and 0 < item["bytes"] <= 1 << 30,
                "安装包大小无效")
        decode(item["sha256"], 32)
    return data


def regular(path):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        require(stat.S_ISREG(os.fstat(fd).st_mode), "只接受普通发行文件")
    except BaseException:
        os.close(fd)
        raise
    return os.fdopen(fd, "rb")


def index(folder):
    with regular(folder / "stable.json") as stream:
        return stream.read(16385)


def permissions(path, gid, mode):
    if gid is not None:
        os.chown(path, 0, gid)
    path.chmod(mode)


def verify_files(folder, data, output=None, gid=None):
    build = folder / data["build"]
    require(build.is_dir() and not build.is_symlink(), "找不到当前构建目录")
    for platform in PLATFORMS:
        meta = data[platform]
        digest = hashlib.sha256()
        with regular(build / platform) as stream:
            require(os.fstat(stream.fileno()).st_size == meta["bytes"], "安装包大小不匹配")
            copy = (output / platform).open("xb") if output else None
            try:
                remaining = meta["bytes"]
                while remaining:
                    block = stream.read(min(1 << 20, remaining))
                    require(block, "安装包不完整")
                    remaining -= len(block)
                    digest.update(block)
                    if copy:
                        copy.write(block)
                require(not stream.read(1) and digest.digest() == decode(meta["sha256"], 32),
                        f"{platform} 安装包摘要不匹配")
                if copy:
                    copy.flush()
                    os.fsync(copy.fileno())
            finally:
                if copy:
                    copy.close()
        if output:
            permissions(output / platform, gid, 0o640)


def status(folder):
    if not (folder / "stable.json").exists():
        print("尚未发布客户端版本")
        return
    data = manifest(index(folder), current=False)
    verify_files(folder, data)
    expiry = datetime.datetime.fromtimestamp(data["expires"], datetime.timezone.utc)
    state = "已过期" if time.time() >= data["expires"] else "有效"
    print(data["build"], "· Mac、Windows 摘要通过 ·", state, "· 截止", expiry.isoformat())


@contextmanager
def locked_mirror(dest):
    require(dest.resolve() == dest and dest.stat().st_uid == os.geteuid() and
            not dest.stat().st_mode & 0o022, "镜像目录需由管理员管理，不允许符号链接")
    with os.fdopen(os.open(dest / ".publish.lock", os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW,
                           0o600), "r+") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        history = dest / ".history"
        require(not history.is_symlink() and (not history.exists() or
                (history.is_dir() and history.stat().st_uid == os.geteuid() and
                 not history.stat().st_mode & 0o077)), "检查镜像历史目录权限")
        yield history


def cleanup(dest, remove=None):
    """Only a signed, superseded release can be retired. Preview by default."""
    with locked_mirror(dest) as history:
        live = manifest(index(dest), current=False)
        verify_files(dest, live)
        current = live["build"]
        entries = {}
        for path in history.glob("phase1-*.json"):
            with regular(path) as stream:
                data = manifest(stream.read(16385), current=False)
            require(path.stem == data["build"] and data["issued"] <= live["issued"],
                    "版本历史与当前清单不符")
            if path.stem != current:
                entries[path.stem] = data
        previous = max(entries, key=lambda k: entries[k]["issued"], default=None)
        print(current, "· 当前版，保留")
        eligible = set()
        for name, entry in entries.items():
            # A renewal may have a shorter validity than a previously issued
            # index for the same bytes. Retain the full possible window.
            if name == previous:
                print(name, "· 上一版，保留")
            elif time.time() < entry["issued"] + 91 * 86400:
                print(name, "· 下载保留期内")
            else:
                eligible.add(name)
                print(name, "· 可清理")
        for path in dest.glob("phase1-*"):
            if path.name not in entries and path.name != current:
                print(path.name, "· 缺少发行记录，保留")
        if remove is None:
            return eligible
        require(remove in eligible and live["expires"] > time.time(),
                "指定版本不可移除，或当前清单已过期")
        root = dest / remove
        require(not root.is_symlink() and root.is_dir() and root.stat().st_uid == os.geteuid()
                and not root.stat().st_mode & 0o022 and
                {p.name for p in root.iterdir()} == set(PLATFORMS), "构建目录有额外文件或权限异常")
        verify_files(dest, entries[remove])
        for name in PLATFORMS:
            (root / name).unlink()
        root.rmdir()
        (history / (remove + ".json")).unlink()
        print(remove, "· 已清理")


def publish(source, dest, gid):
    require(source.resolve() == source and source.is_dir(), "使用完整的发行目录路径，不含符号链接")
    raw = index(source)
    data = manifest(raw)
    if not dest.exists():
        dest.mkdir(mode=0o700)
        permissions(dest, gid, 0o750)
    with locked_mirror(dest) as history:
        previous = None
        if (dest / "stable.json").exists():
            previous = index(dest)
            old = manifest(previous, current=False)
            require(previous == raw or data["issued"] > old["issued"], "不能覆盖更新的清单")
        with tempfile.TemporaryDirectory(prefix=".publishing-", dir=dest) as scratch:
            working = Path(scratch)
            target = dest / data["build"]
            if target.exists():
                verify_files(dest, data)
            else:
                ready = working / "ready"
                ready.mkdir(mode=0o700)
                verify_files(source, data, ready, gid)
                permissions(ready, gid, 0o750)
                ready.rename(target)
            # Readers see either the complete old channel or the complete
            # new channel. Keep older directories for in-flight downloads.
            pending = working / "stable.json"
            with pending.open("xb") as out:
                out.write(raw)
                out.flush()
                os.fsync(out.fileno())
            permissions(pending, gid, 0o640)
            if previous and old["build"] != data["build"]:
                history.mkdir(mode=0o700, exist_ok=True)
                receipt = working / "prior.json"
                receipt.write_bytes(previous)
                receipt.replace(history / (old["build"] + ".json"))
            pending.replace(dest / "stable.json")
    print("已发布", data["build"], "· Mac 与 Windows 安装包均已校验")
