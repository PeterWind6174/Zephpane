#!/bin/sh
# No installation. All shell variables and Rust/Node build output stay local to this process.
set -eu
umask 077
root=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
cd "$root/server"
if [ -x "$root/build/tools/cargo/bin/cargo" ]; then
    export RUSTUP_HOME="$root/build/tools/rustup"
    export PATH="$root/build/tools/cargo/bin:$PATH"
fi
export CARGO_HOME="$root/build/server-tools"
export CARGO_TARGET_DIR="$root/build/server-qa/dist-target"
export TMPDIR="$root/build/server-qa/tmp"
export CARGO_BUILD_JOBS=3
export RUSTFLAGS="--remap-path-prefix=$root=/zephpane -C strip=symbols"
export CFLAGS="-ffile-prefix-map=$root=/zephpane"
mkdir -p "$CARGO_HOME" "$TMPDIR"
if [ "$#" -eq 1 ] && [ "$1" = --fetch ]; then
    host=$(rustc -vV | awk '/^host:/ {print $2}')
    cargo fetch --locked --target "$host"
fi
cargo fmt --check
cargo clippy --locked --offline --all-targets -- -D warnings
cargo test --locked --offline
cargo build --locked --offline --release
export ZP_TEST_BINARY="$CARGO_TARGET_DIR/release/zephpane-server"
node --check ui/app.js
node --check examples/client.mjs
node --test tests/*.test.mjs
python3 -B deploy/smoke.py "$ZP_TEST_BINARY" --workdir "$TMPDIR"
