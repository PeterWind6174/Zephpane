#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build_dir=${1:-build/mac}
kit=${QT_KIT:-"$HOME/Qt/6.11.1/macos"}
id=$(cat "$build_dir/build-id.txt")
printf '%s\n' "$id" | grep -Eq '^phase1-[0-9a-f]{12}$'
out="dist/$id/mac"
mode=${2:-}
if [ "$mode" = --development ]; then
    test -n "${ZP_CODESIGN_IDENTITY:-}" && test "$ZP_CODESIGN_IDENTITY" != "-" || exit 2
    export ZP_DEVELOPMENT_BUILD="$id"
    out="build/fixed/$id"
elif [ -n "$mode" ]; then
    echo "Unknown package mode: $mode" >&2
    exit 2
fi
for file in "$out/Zephpane.app" "$out/Zephpane-mac-arm64.zip"; do
    if [ -e "$file" ] || [ -L "$file" ]; then
        echo "Refusing to merge with an existing package: $file" >&2
        exit 1
    fi
done
mkdir -p "$out"
stage=$(mktemp -d "$PWD/build/package.XXXXXX")
trap 'rm -rf "$stage"' EXIT
app="$stage/Zephpane.app"
ditto "$build_dir/Zephpane.app" "$app"
mkdir -p "$app/Contents/Resources"
printf '%s\n' "$id" > "$app/Contents/Resources/ZephpaneVersion"
# Keep the release protocol with the signed artifact, including when an
# archived build is published later from a newer source checkout.
range=$(sed -nE 's/^.*protocolMin = ([0-9]+), protocolMax = ([0-9]+);.*/\1 \2/p' session-core/native/compatibility.h)
printf '%s\n' "$range" | grep -Eq '^[0-9]+ [0-9]+$'
printf '%s\n' "$range" > "$app/Contents/Resources/ZephpaneProtocol"
notices="$app/Contents/Resources/Notices"
test -s LICENSES/Cargo-dependencies.txt
mkdir -p "$notices"
cp LICENSE LICENSES/*.txt "$notices"
cp build/tools/webrtc/mac-arm64-release/LICENSE.md "$notices/WebRTC.md"
cp "$kit/../../Licenses/LICENSE" "$notices/Qt-LICENSE.txt"
cp "$kit/../../Licenses/Copyright.txt" "$notices/Qt-Copyright.txt"
cp THIRD_PARTY.md "$notices"
if [ -d build/tools/rustup/toolchains/1.100.0-aarch64-apple-darwin ]; then
    rust_docs=build/tools/rustup/toolchains/1.100.0-aarch64-apple-darwin/share/doc/rust
else
    rust_docs="$(rustc --print sysroot)/share/doc/rust"
fi
cp "$rust_docs/COPYRIGHT-library.html" "$notices/Rust-library.html"
python3 scripts/deploy-qt.py "$app" "$kit" ${mode:+"$mode"}
# Validate the deployed bundle, including builds made outside the usual tree.
usage=$(plutil -extract NSLocalNetworkUsageDescription raw "$app/Contents/Info.plist")
test -n "$usage"
for lang in en zh-Hans zh-Hant; do
    strings="$lang.lproj/InfoPlist.strings"
    dest="$app/Contents/Resources/$strings"
    plutil -lint "$dest"
    cmp "endpoints/macos/viewer/$strings" "$dest"
    test -n "$(plutil -extract NSLocalNetworkUsageDescription raw "$dest")"
done
for helper in MacOS/ZephpaneAgent MacOS/ZephpaneShortcut Helpers/ZephpaneStart.app; do
    codesign --verify --strict "$app/Contents/$helper"
done
codesign --verify --deep --strict --verbose=2 "$app"
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QML_DISABLE_DISK_CACHE=1 \
    "$app/Contents/MacOS/Zephpane" --smoke
"$app/Contents/MacOS/Zephpane" --version
ditto -c -k --keepParent "$app" "$stage/Zephpane-mac-arm64.zip"
if [ "$mode" = --development ]; then
    mv "$stage/Zephpane-mac-arm64.zip" "$out/"
    exit 0
fi
mv "$app" "$out/Zephpane.app"
mv "$stage/Zephpane-mac-arm64.zip" "$out/"
rmdir "$stage"
shasum -a 256 "$out/Zephpane-mac-arm64.zip"
if [ "${ZP_PACKAGE_DMG:-0}" = 1 ]; then
    python3 -B scripts/package-dmg.py "$id"
fi
