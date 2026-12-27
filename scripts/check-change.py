"""Build only selected L0 targets and run their local tests from the repository root."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
HOST = {"darwin": "mac", "win32": "win"}.get(sys.platform)

# Standalone tests (no arguments), Mac QtTest functions, Windows QtTest functions.
# Keep this an allowlist. An unfiltered QtTest run also starts desktop helpers.
CHECKS = {
    "startup": ("", "isolatedStartup", "installedNearby"),
    "navigation": ("", "navigation", "navigation"),
    "display": ("viewport_test", "displayControls", ""),
    "pacing": ("frame_pacing_test", "", ""),
    "latency": ("sctp_recovery_test", "controlWhileOccluded viewerLinkRecovery pictureFallbackNotice", ""),
    "video": ("frame_pacing_test", "delaySampling frameTurns recentFramePeaks senderTailReports interruptedReceipt", ""),
    "focus": ("activation_intent_test foreground_change_test", "", ""),
    "input": ("pointer_test selection_input_test policy_test", "cursorOwnership smartHandoff inputStatusAndPause", ""),
    "recovery": ("link_retry_test", "retryReceipt viewerLinkRecovery smartHandoff", "interruptedSessionHint"),
    "placement": ("", "fusionPlacement", ""),
    "lock": ("", "desktopReturnGuards desktopReconnectGuards desktopReconnectProtocol", "managedLifecycle interruptedSessionHint"),
    "service": ("service_lifecycle_test", "", "crashPolicy managedLifecycle workspaceServiceStatus"),
    "pairing": ("identity_test", "nearbyPairing lanPairing", "nearbySingleDecision nearbyConsentUI"),
    "account": ("", "accountViews deviceHome", "independentAccountTrust standbyPermissions"),
    "permissions": ("policy_test", "accountViews retryReceipt", "deviceLimits personalAgentSwitch localSafetyLock"),
    "menu": ("", "localStartMenu", "startMenuRanks"),
    "catalog": ("catalog_budget_test", "catalogReads catalogBatch lateIcon", ""),
    "shortcuts": ("", "shortcutBackground shortcutStaleJobs", ""),
    "writeback": ("", "personalTransfer scopedWriteback", ""),
    "updates": ("", "updateChecks", "releaseNotice"),
    "workspace": ("", "workspace deviceHome", "pairingFromDevices deviceLimits"),
    "roaming": ("", "sleepIntent retryReceipt viewerLinkRecovery personalScreenControls", "interruptedSessionHint"),
    "picture": ("policy_test frame_pacing_test", "pictureDecisions pictureFallbackNotice diagnosticSnapshot", ""),
}


def environment(win):
    env = os.environ.copy()
    if win:
        tools = Path(env.get("ZP_TEST_ROOT", Path.home() / "ZephpanePhase1")) / "tools"
        qt = Path(env.get("ZP_QT_KIT", tools / "Qt/6.11.1/msvc2022_64"))
        env["PATH"] = os.pathsep.join([str(qt / "bin"), str(tools / "offline/rust/bin"), env["PATH"]])
        env["CARGO_HOME"] = str(tools / "cargo-cache")
        env["RUSTFLAGS"] = "-C target-feature=+crt-static"
        env["VSLANG"] = "1033"
        env["QT_QPA_FONTDIR"] = str(Path(os.environ["SystemRoot"]) / "Fonts")
    elif (ROOT / "build/tools/cargo/bin/cargo").is_file():
        tools = ROOT / "build/tools"
        env["CARGO_HOME"] = str(tools / "cargo")
        env["RUSTUP_HOME"] = str(tools / "rustup")
        env["PATH"] = str(tools / "cargo/bin") + os.pathsep + env["PATH"]
    for name in tuple(env):
        if name.startswith("ZP_TEST_") or name in {"ZP_CAPTURE_WORKSPACE", "ZP_AX_TEST", "ZP_ACCOUNT_FIXTURE"}:
            del env[name]
    env.update(CARGO_NET_OFFLINE="true", RUSTUP_AUTO_INSTALL="0",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
               QML_DISABLE_DISK_CACHE="1", ZP_TEST_MEMORY_BOARD="1")
    return env


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("areas", nargs="*", metavar="AREA", help="one or more groups shown by --list")
    parser.add_argument("--case", action="append", default=[], help="one listed QtTest function, repeatable")
    parser.add_argument("--platform", choices=("mac", "win"), default=HOST)
    parser.add_argument("--build-dir", type=Path, default=os.environ.get("ZP_BUILD_DIR") or None)
    parser.add_argument("--list", action="store_true", help="show local groups and exact test names")
    parser.add_argument("--dry-run", action="store_true", help="print commands without running them")
    args = parser.parse_intermixed_args()
    if not args.platform:
        parser.error("select --platform mac or win for --list or --dry-run")
    win = args.platform == "win"
    qt = "win_workspace_test" if win else "viewer_test"
    checks = {key: (native.split(), (pc if win else mac).split())
              for key, (native, mac, pc) in CHECKS.items() if native or (pc if win else mac)}
    # Bitmap import uses a Windows-only DIB target. The Mac side exercises
    # Finder preparation against a memory board, without opening Finder.
    checks["clipboard"] = (["dib_test"], []) if win else ([], ["clipboardImageCodec", "personalTransfer"])
    # No Paint flag or live Shell operations. These use local fixtures and
    # the Mac's in-memory pasteboard just like the clipboard checks above.
    checks["documents"] = (["host_test", "document_test"], []) if win else ([], ["transferCenter", "personalTransfer"])
    if args.list:
        for key, (native, cases) in checks.items():
            print(f"{key:12}", *native, *([qt, *cases] if cases else []))
        return 0
    if not args.areas and not args.case:
        parser.error("choose an AREA or --case from --list")
    if not args.dry_run and (not HOST or args.platform != HOST):
        parser.error("run on the selected platform, or preview with --dry-run")
    native, cases = [], []
    for key in args.areas:
        if key not in checks:
            parser.error(f"unknown group for {args.platform}: {key} (see --list)")
        native.extend(checks[key][0])
        cases.extend(checks[key][1])
    allowed = {name for _, names in checks.values() for name in names}
    for name in args.case:
        if name not in allowed:
            parser.error(f"not a local {qt} case: {name} (see --list)")
        cases.append(name)

    build = args.build_dir or Path(f"build/round5-{args.platform}")
    if not args.build_dir and not (ROOT / build / "CMakeCache.txt").is_file():
        build = Path("build") / args.platform
    if not args.dry_run and not (ROOT / build / "CMakeCache.txt").is_file():
        parser.error(f"no CMake cache in {build}, select a configured Ninja build with --build-dir")
    native = list(dict.fromkeys(native))
    targets = native + ([qt] if cases else [])
    jobs = os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL") or str(2 if win else min(os.cpu_count() or 2, 6))
    if not jobs.isdecimal() or int(jobs) < 1:
        parser.error("CMAKE_BUILD_PARALLEL_LEVEL must be a positive integer")
    commands = [["cmake", "--build", str(build), "--parallel", jobs, "--target", *targets]]
    for target in targets:
        tests = list(dict.fromkeys(cases)) if target == qt else []
        commands.append([str(build / (target + (".exe" if win else ""))), *tests])
    env = None if args.dry_run else environment(win)
    for command in commands:
        print(subprocess.list2cmdline(command) if win else shlex.join(command), flush=True)
        if not args.dry_run:
            try:
                result = subprocess.run(command, cwd=ROOT, env=env,
                                        timeout=None if command[0] == "cmake" else 60)
            except (OSError, subprocess.TimeoutExpired) as exc:
                sys.exit(str(exc))
            if result.returncode:
                return result.returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
