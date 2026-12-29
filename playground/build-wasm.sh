#!/bin/sh
# Build playground/upi.wasm: the native C interpreter compiled to
# wasm32-wasi (reactor model, upi_run_source exported). Needs a WASI
# SDK (https://github.com/WebAssembly/wasi-sdk/releases): set
# WASI_SDK to its directory, or install it at /opt/wasi-sdk.
# The .wasm binary is a build artifact, not committed; the GitHub
# Pages workflow builds it and ships it next to index.html, where
# the playground prefers it and falls back to upi.js without it.
set -eu
cd "$(dirname "$0")/.."
SDK="${WASI_SDK:-/opt/wasi-sdk}"
# Prefer the SDK clang so the link step finds wasm-ld even when the
# host clang has no WebAssembly linker (common on developer machines).
if [ -z "${CLANG:-}" ]; then
    if [ -x "$SDK/bin/clang" ]; then
        CLANG="$SDK/bin/clang"
    else
        CLANG=clang
    fi
fi
if [ ! -d "$SDK/share/wasi-sysroot" ]; then
    echo "error: WASI SDK not found at $SDK (set WASI_SDK=/path/to/wasi-sdk)" >&2
    echo "download: https://github.com/WebAssembly/wasi-sdk/releases" >&2
    exit 1
fi
RESOURCE_DIR=""
for d in "$SDK"/lib/clang/*; do
    [ -d "$d" ] && RESOURCE_DIR="$d"
done
# -wasm-enable-sjlj: the embed API uses setjmp/longjmp for errors, so
# the browser needs WebAssembly exception handling; index.html falls
# back to the JS interpreter where that is unavailable.
# stack-size: deep recursion (count 200 in the tests) overflows the
# default WASM stack.
"$CLANG" --target=wasm32-wasip1 \
    --sysroot="$SDK/share/wasi-sysroot" \
    ${RESOURCE_DIR:+-resource-dir="$RESOURCE_DIR"} \
    -O2 -w -DUPI_NO_MAIN -Iinclude \
    -mllvm -wasm-enable-sjlj -mexec-model=reactor \
    -Wl,--export=upi_run_source -Wl,--export=upi_version \
    -Wl,--export=upi_check_source \
    -Wl,--export=malloc -Wl,--export=free -Wl,--export-memory \
    -Wl,-z,stack-size=8388608 \
    -o playground/upi.wasm native/upi.c -lsetjmp -lm
echo "playground/upi.wasm ($(wc -c < playground/upi.wasm) bytes)"
