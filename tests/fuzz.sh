#!/bin/sh
# Build the ASan/UBSan fuzz driver and run a bounded, seeded mutation
# pass over tests/fuzz/corpus. Used by CI and `make test-fuzz`.
set -eu
cd "$(dirname "$0")/.."
# Prefer gcc: some environments ship clang without compiler-rt sanitizer libs.
if [ -z "${CC:-}" ]; then
    if command -v gcc >/dev/null 2>&1; then CC=gcc; else CC=cc; fi
fi
ITERS="${UPI_FUZZ_ITERS:-250}"
SEED="${UPI_FUZZ_SEED:-1}"
mkdir -p build
$CC -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DUPI_NO_MAIN -Iinclude -c native/upi.c -o build/upi-fuzz-lib.o
$CC -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -Iinclude -c native/fuzz_upi.c -o build/fuzz_upi.o
$CC -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -c tests/fuzz_driver.c -o build/fuzz_driver.o
LIBS="-lm -pthread"
if pkg-config --exists openssl 2>/dev/null; then
    LIBS="$LIBS $(pkg-config --libs openssl)"
    TLSDEF="-DUPI_WITH_TLS"
else
    TLSDEF=""
fi
# Rebuild the interpreter object with TLS when OpenSSL is present so
# https parsing paths are fuzzed too.
if [ -n "$TLSDEF" ]; then
    $CC -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
        -DUPI_NO_MAIN $TLSDEF -Iinclude -c native/upi.c -o build/upi-fuzz-lib.o
fi
$CC -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -o build/fuzz_driver build/fuzz_driver.o build/fuzz_upi.o \
    build/upi-fuzz-lib.o $LIBS
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}" \
UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1:print_stacktrace=1}" \
    ./build/fuzz_driver tests/fuzz/corpus "$ITERS" "$SEED"
