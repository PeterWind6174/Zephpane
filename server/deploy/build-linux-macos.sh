#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Apple Silicon -> x86_64 Linux/musl. Run from a Zephpane checkout.
set -eu
umask 077
root=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
cd "$root/server"
export RUSTUP_HOME="$root/build/tools/rustup"
export PATH="$root/build/tools/cargo/bin:$PATH"
export CARGO_HOME="$root/build/server-tools"
export CARGO_TARGET_DIR="$root/build/server-qa/dist-target"
export TMPDIR="$root/build/server-qa/tmp"
export ZIG_GLOBAL_CACHE_DIR="$root/build/server-qa/zig-cache"
export ZIG_LOCAL_CACHE_DIR="$root/build/server-qa/zig-local"
export CARGO_BUILD_JOBS=3
mkdir -p "$CARGO_HOME" "$TMPDIR" "$ZIG_GLOBAL_CACHE_DIR" "$ZIG_LOCAL_CACHE_DIR"
test "$(uname -sm)" = "Darwin arm64"
test "$(rustc --version | cut -d ' ' -f2)" = "1.100.0"

unpack() {
    name=$1
    url=$2
    digest=$3
    file="${4:-$CARGO_HOME/$name.tar.xz}"
    if [ ! -f "$file" ]; then
        curl --fail --location --retry 3 --proto '=https' --silent --show-error "$url" --output "$file.part"
        mv "$file.part" "$file"
    fi
    actual=$(shasum -a 256 "$file" | cut -d ' ' -f1)
    if [ "$actual" != "$digest" ]; then
        printf 'Unexpected SHA-256 for %s\n' "$name" >&2
        exit 1
    fi
    if [ ! -d "$CARGO_HOME/$name" ]; then
        tar -xJf "$file" -C "$CARGO_HOME"
    fi
}

target=x86_64-unknown-linux-musl
standard=rust-std-1.100.0-$target
zig=zig-aarch64-macos-0.15.2
unpack "$standard" "https://static.rust-lang.org/dist/2026-11-12/$standard.tar.xz" \
  9d5211bc7b40195f9700a6f9133831832a32f50d0e2a2c0ae8af801e7656de5c
unpack "$zig" "https://ziglang.org/download/0.15.2/$zig.tar.xz" \
  3cc2bab367e185cdfb27501c4b30b1b0653c28d9f73df8dc91488e66ece5fa6b "${ZP_ZIG_ARCHIVE:-}"
export ZP_ZIG="$CARGO_HOME/$zig/zig"
test "$("$ZP_ZIG" version)" = 0.15.2
prefix="$CARGO_HOME/$standard/rust-std-$target"
test -d "$prefix/lib/rustlib/$target/lib/self-contained"
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_LINKER="$(rustc --print sysroot)/lib/rustlib/aarch64-apple-darwin/bin/rust-lld"
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_RUSTFLAGS="--remap-path-prefix=$root=/zephpane --sysroot=$prefix -C linker-flavor=ld.lld -C target-feature=+crt-static -C strip=symbols"
export CFLAGS_x86_64_unknown_linux_musl="-ffile-prefix-map=$root=/zephpane"
export CC_x86_64_unknown_linux_musl="$root/server/deploy/zig-cc.sh"
export AR_x86_64_unknown_linux_musl="$root/server/deploy/zig-ar.sh"

if [ "$#" -eq 1 ] && [ "$1" = --fetch ]; then
    cargo fetch --target "$target" --locked
fi
cargo build --target "$target" --release --offline --locked
binary="$CARGO_TARGET_DIR/$target/release/zephpane-server"
file "$binary"
python3 - "$binary" <<'PY'
import struct
import sys
from pathlib import Path
data = Path(sys.argv[1]).read_bytes()
if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != 62:
    sys.exit("Expected an x86_64 ELF executable")
off = struct.unpack_from('<Q', data, 32)[0]
size, count = struct.unpack_from('<HH', data, 54)
for i in range(count):
    header = off + size * i
    kind = struct.unpack_from('<I', data, header)[0]
    if kind == 3:
        sys.exit("Unexpected ELF interpreter")
    if kind == 2:
        start = struct.unpack_from('<Q', data, header + 8)[0]
        length = struct.unpack_from('<Q', data, header + 32)[0]
        if any(struct.unpack_from('<q', data, j)[0] == 1 for j in range(start, start + length, 16)):
            sys.exit("Unexpected DT_NEEDED dependency")
print("x86_64 ELF has no PT_INTERP or DT_NEEDED")
PY
shasum -a 256 "$binary"
