#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
if [ -x build/tools/cargo/bin/cargo ]; then
    export CARGO_HOME="$PWD/build/tools/cargo" RUSTUP_HOME="$PWD/build/tools/rustup"
    export PATH="$CARGO_HOME/bin:$PATH"
fi
cargo test --offline --locked
cmake --preset mac "$@"
cmake --build --preset mac
ctest --preset mac
