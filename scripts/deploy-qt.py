"""Package QML modules named by the kit's import scanner and the Cocoa platform."""
import json
from pathlib import Path
import os
import plistlib
import re
import shutil
import subprocess
import sys

app, kit = (Path(arg).resolve() for arg in sys.argv[1:3])
dev = sys.argv[3:] == ["--development"]
if sys.argv[3:] and not dev:
    raise SystemExit("Unknown deployment option")
contents = app / "Contents"
qml_root = kit / "qml"
scan = subprocess.check_output([
    kit / "libexec/qmlimportscanner", "-rootPath", "endpoints/ui",
    "-importPath", qml_root,
])
plugins = set()
for module in json.loads(scan):
    if not module.get("path") or module["type"] != "module":
        continue
    root = Path(module["path"]).resolve()
    for directory, children, files in os.walk(root):
        directory = Path(directory)
        # Each nested qmldir belongs to a separate import. Descend into
        # asset directories, and let the scanner select child modules.
        children[:] = [d for d in children if not (directory/d/"qmldir").exists()]
        target = contents/"Resources/qml"/directory.relative_to(qml_root)
        target.mkdir(parents=True, exist_ok=True)
        for file in files:
            shutil.copy2(directory/file, target/file)
            if file.endswith(".dylib"):
                plugins.add(target/file)
for name in ["platforms/libqcocoa.dylib", "platforms/libqoffscreen.dylib", "styles/libqmacstyle.dylib",
             "imageformats/libqsvg.dylib"]:
    source = kit/"plugins"/name
    if source.exists():
        target = contents/"PlugIns"/name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        plugins.add(target)
(contents/"Resources/qt.conf").write_text("[Paths]\nPlugins = PlugIns\nQmlImports = Resources/qml\n")
subprocess.run([kit/"bin/macdeployqt", app, "-no-plugins", "-no-strip", "-no-codesign",
                *[f"-executable={p}" for p in sorted(plugins)]], check=True)

# Sign from the inside out, after macdeployqt has finalized install names.
# A selected identity is mandatory once supplied. Never downgrade a failed
# development signature to ad hoc in the middle of a release.
identity = os.environ.get("ZP_CODESIGN_IDENTITY") or "-"
helpers = [contents / "MacOS/ZephpaneAgent", contents / "MacOS/ZephpaneShortcut",
           contents / "Helpers/ZephpaneStart.app"]
if dev:
    # This private map contains only digest -> display name. Never include
    # local device identities in distribution builds or sign peer-supplied code.
    if not re.fullmatch(r"[0-9a-fA-F]{40}", identity):
        raise SystemExit("Development builds require a code signing certificate")
    build = os.environ["ZP_DEVELOPMENT_BUILD"]
    if not re.fullmatch(r"phase1-[0-9a-f]{12}", build):
        raise SystemExit("Missing development build ID")
    for bundle in [app, helpers[2]]:
        path = bundle / "Contents/Info.plist"
        meta = plistlib.loads(path.read_bytes())
        meta["ZephpaneBuildID"] = build
        path.write_bytes(plistlib.dumps(meta))
    manifest = Path("rollback/agents.json")
    agents = json.loads(manifest.read_text())
    for key, row in sorted(agents.items()):
        if not re.fullmatch(r"[a-f0-9]{32}", key) or not 0 < len(row["name"]) <= 100:
            raise ValueError("Invalid local window helper")
        stem = f"Zephpane-{key}"
        helper = contents / "Helpers" / f"{stem}.app"
        binary = helper / "Contents/MacOS/ZephpaneAgent"
        binary.parent.mkdir(parents=True)
        shutil.copy2(helpers[0], binary)
        # LaunchServices displays localized CFBundleDisplayName in Dock/Finder
        # only when Info.plist's unlocalized CFBundleName matches the on-disk
        # bundle stem and LSHasLocalizedDisplayName is true with InfoPlist.strings.
        info = dict(CFBundleInfoDictionaryVersion="6.0",
                    CFBundleDevelopmentRegion="en",
                    CFBundleIdentifier="org.zephpane.agent." + key,
                    CFBundleName=stem, CFBundleDisplayName=stem,
                    CFBundleExecutable=binary.name, CFBundlePackageType="APPL",
                    CFBundleVersion="1", NSPrincipalClass="NSApplication",
                    LSHasLocalizedDisplayName=True,
                    ZephpaneBuildID=build)
        if row.get("accessory"):
            info["LSUIElement"] = True
        (helper / "Contents/Info.plist").write_bytes(plistlib.dumps(info))
        localized = plistlib.dumps(
            dict(CFBundleName=row["name"], CFBundleDisplayName=row["name"]))
        for lang in ("Base.lproj", "en.lproj", "zh-Hans.lproj", "zh-Hant.lproj"):
            lproj = helper / "Contents/Resources" / lang
            lproj.mkdir(parents=True, exist_ok=True)
            (lproj / "InfoPlist.strings").write_bytes(localized)
        helpers.append(helper)
    (contents / "Resources/WindowHelpers.json").write_text(json.dumps(sorted(agents)))
for component in (sorted(plugins) + sorted((contents / "Frameworks").glob("*.framework"))
                  + helpers + [app]):
    if not component.exists():
        raise FileNotFoundError(component)
    subprocess.run(["/usr/bin/codesign", "--force", "--sign", identity,
                    "--timestamp=none", component], check=True)
