"""In-place maintenance of the control service in an existing wizard install."""

import hashlib
import http.client
import os
import re
import subprocess
import tempfile
import time
from pathlib import Path

from diagnose import Endpoint, require
from releases import regular


def digest(path, dest=None):
    sha = hashlib.sha256()
    with regular(path) as src:
        size = os.fstat(src.fileno()).st_size
        require(0 < size <= 256 * 1024**2, "控制程序大小异常")
        while block := src.read(1024 * 1024):
            sha.update(block)
            if dest:
                dest.write(block)
    return sha.hexdigest()


def installed(root):
    for label, name in [("正在使用", "zephpane-server"), ("回退版本", "zephpane-server.previous")]:
        path = root / name
        if path.exists():
            require(path.stat().st_uid == 0 and not path.stat().st_mode & 0o022,
                    "控制程序需由管理员管理")
            print(label, digest(path))


def control(root, cfg, start):
    project = cfg["project"]
    require(re.fullmatch(r"zephpane-[a-f0-9]{12}", project), "实例名称异常")
    if cfg["mode"] == "systemd":
        name = project + "-control.service"
        units = Path("/run/systemd/system" if cfg["runtime"] else "/etc/systemd/system")
        unit = units / name
        require(unit.is_symlink() and unit.readlink() == root / name, "未找到此实例的控制单元")
        cmd = ["systemctl", "start" if start else "stop", name]
    else:
        require(cfg["mode"] == "compose", "实例模式不支持")
        cmd = ["docker", "compose", "--project-name", project, "-f", root / "compose.json"]
        # An existing bind mount can still point at the old inode.
        cmd += ["up", "-d", "--no-deps", "--force-recreate", "control"] if start else ["stop", "control"]
    subprocess.run(cmd, cwd=root, check=True, timeout=40)


def restart(root, cfg, ep):
    control(root, cfg, True)
    deadline = time.monotonic() + 10
    while True:
        try:
            ep.inspect()
            return
        except (OSError, ValueError, RuntimeError, http.client.HTTPException):
            if time.monotonic() >= deadline:
                raise
            time.sleep(.25)


def replace(root, cfg, source, expected, snapshot_digest):
    """Change only the executable. Never migrate the DB or restore a past trust list."""
    binary = root / "zephpane-server"
    previous = root / "zephpane-server.previous"
    state = root / "store" / "instance"
    require(cfg["uid"] > 0 and cfg["gid"] > 0 and (root / "public_key").is_file(),
            "需先完成原实例初始化并核对公钥")
    installed(root)
    if source is None:
        require(previous.is_file(), "还没有可回退的控制程序")
        source = previous
        expected = digest(previous)
    else:
        require(re.fullmatch(r"[0-9a-f]{64}", expected or ""), "请提供可信来源的控制程序 SHA-256")
    require(source.is_absolute() and source == source.resolve() and not source.is_symlink(),
            "新版本需使用无链接的绝对路径")
    ep = Endpoint(root, cfg)
    require(not ep.inspect()["setup"], "需先完成首次管理员设置")
    options = dict(cwd=root, user=cfg["uid"], group=cfg["gid"], extra_groups=[],
                   env=dict(ZP_STATE=str(state), ZP_LISTEN=f"127.0.0.1:{cfg['control']}"),
                   timeout=40, text=True)
    with tempfile.TemporaryDirectory(prefix=".control-", dir=root) as tmp:
        staged, saved = Path(tmp) / "next", Path(tmp) / "saved"
        with staged.open("xb") as f:
            require(digest(source, f) == expected, "控制程序 SHA-256 不匹配，原服务未停机")
            if digest(binary) == expected:
                print("控制程序已是指定版本，在线检查通过，未重启。")
                return
            f.flush()
            os.fchmod(f.fileno(), 0o555)
            os.fsync(f.fileno())
        os.link(binary, saved, follow_symlinks=False)
        swapped = False
        try:
            control(root, cfg, False)
            name = subprocess.check_output([binary, "backup"], **options).strip()
            require(re.fullmatch(r"backup-\d+-[A-Za-z0-9_-]+\.sqlite", name), "备份文件名异常")
            print("升级前快照", name, snapshot_digest(state / name), flush=True)
            os.replace(staged, binary)
            swapped = True
            # check opens a compatible DB only. Schema upgrades are a separate,
            # explicit operator decision with a separate recovery strategy.
            subprocess.run([binary, "check"], check=True, **options)
            restart(root, cfg, ep)
            os.replace(saved, previous)
        except (Exception, KeyboardInterrupt) as exc:
            if swapped:
                os.replace(saved, binary)
                control(root, cfg, False)
            restart(root, cfg, ep)
            raise RuntimeError(f"更换未完成，已复核原服务在线。{exc}") from exc
    print("控制服务已恢复，HTTPS 与原公钥核验通过。")
    installed(root)
