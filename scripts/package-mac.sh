#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build_dir=${1:-build/mac}
kit=${QT_KIT:-"$HOME/Qt/6.11.1/macos"}
id=$(cat "$build_dir/build-id.txt")
out="dist/$id/mac"
mkdir -p "$out"
stage=$(mktemp -d "$PWD/build/package.XXXXXX")
app="$stage/Zephpane.app"
ditto "$build_dir/Zephpane.app" "$app"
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
python3 scripts/deploy-qt.py "$app" "$kit"
codesign --verify --deep --strict --verbose=2 "$app"
"$app/Contents/MacOS/Zephpane" --smoke
"$app/Contents/MacOS/Zephpane" --version
ditto "$app" "$out/Zephpane.app"
ditto -c -k --keepParent "$app" "$out/Zephpane-mac-arm64.zip"
shasum -a 256 "$out/Zephpane-mac-arm64.zip"
