#!/bin/sh
set -eu
# cc-rs adds an LLVM triple. Zig accepts its own architecture-OS-ABI spelling.
for arg do
    shift
    case "$arg" in
        --target=x86_64-unknown-linux-musl) ;;
        *) set -- "$@" "$arg" ;;
    esac
done
exec "$ZP_ZIG" cc -target x86_64-linux-musl "$@"
