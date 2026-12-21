"""Package QML modules named by the kit's import scanner and the Cocoa platform."""
import json
from pathlib import Path
import os
import shutil
import subprocess
import sys

app, kit = (Path(arg).resolve() for arg in sys.argv[1:])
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
for component in (sorted(plugins) + sorted((contents / "Frameworks").glob("*.framework"))
                  + helpers + [app]):
    if not component.exists():
        raise FileNotFoundError(component)
    subprocess.run(["/usr/bin/codesign", "--force", "--sign", identity,
                    "--timestamp=none", component], check=True)
