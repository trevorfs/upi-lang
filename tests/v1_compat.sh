#!/bin/sh
# v1.0 compatibility: the frozen core program must print the same
# result on the native VM, --tree, upi build, the self-hosted
# compiler, and the playground JS engine where the feature exists.
set -eu
cd "$(dirname "$0")/.."
BIN="${1:-native/upi}"
case "$BIN" in
    /*) abs_bin="$BIN" ;;
    *) abs_bin="$PWD/$BIN" ;;
esac
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM
src=tests/59-v1-frozen.upi
expected=tests/59-v1-frozen.out
pass=0
fail=0
ok() { echo "PASS $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }

if "$abs_bin" "$src" >"$tmp/vm.out" && cmp -s "$tmp/vm.out" "$expected"; then
    ok v1-compat-vm
else
    bad v1-compat-vm
    cat "$tmp/vm.out" 2>/dev/null || true
fi
if "$abs_bin" --tree "$src" >"$tmp/tree.out" && cmp -s "$tmp/tree.out" "$expected"; then
    ok v1-compat-tree
else
    bad v1-compat-tree
fi
if command -v cc >/dev/null 2>&1; then
    if "$abs_bin" build "$src" -o "$tmp/built" >"$tmp/build.log" 2>"$tmp/build.err" && \
       "$tmp/built" >"$tmp/built.out" && cmp -s "$tmp/built.out" "$expected"; then
        ok v1-compat-build
    else
        bad v1-compat-build
        cat "$tmp/build.err" 2>/dev/null || true
    fi
    if "$abs_bin" selfhost/compiler.upi "$src" "$tmp/self.c" >"$tmp/self.log" 2>"$tmp/self.err" && \
       cc -O2 -o "$tmp/self" "$tmp/self.c" -lm && \
       "$tmp/self" >"$tmp/self.out" && cmp -s "$tmp/self.out" "$expected"; then
        ok v1-compat-selfhost
    else
        bad v1-compat-selfhost
        cat "$tmp/self.err" 2>/dev/null || true
    fi
fi
if command -v node >/dev/null 2>&1; then
    if node -e '
      const fs = require("fs");
      const Upi = require("./playground/upi.js");
      const src = fs.readFileSync("tests/59-v1-frozen.upi", "utf8");
      const expected = fs.readFileSync("tests/59-v1-frozen.out", "utf8");
      const out = Upi.run(src).output;
      if (out !== expected) {
        console.error("playground mismatch\n" + out);
        process.exit(1);
      }
    '; then
        ok v1-compat-playground
    else
        bad v1-compat-playground
    fi
fi
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
