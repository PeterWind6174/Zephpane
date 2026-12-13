#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
if [ -x build/tools/cargo/bin/cargo ]; then
    export CARGO_HOME="$PWD/build/tools/cargo" RUSTUP_HOME="$PWD/build/tools/rustup"
    export PATH="$CARGO_HOME/bin:$PATH"
fi
build_dir=${ZP_BUILD_DIR:-build/mac}
cargo test --offline --locked --target-dir "$build_dir/cargo"
cmake --preset mac -B "$build_dir" "$@"
cmake --build "$build_dir"
set --
if [ "${ZP_NONINTERACTIVE:-0}" = 1 ]; then
    set -- -LE interactive
fi
ctest --test-dir "$build_dir" --output-on-failure --timeout 90 "$@"
