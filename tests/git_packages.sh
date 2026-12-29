#!/bin/sh
# Offline Git-URL package tests: file:// clones, pinned refs, lockfile
# creation, reproducible reinstall, tamper detection, and the existing
# local directory / registry installs. No network is touched.
set -eu
cd "$(dirname "$0")/.."
BIN="${1:-native/upi}"
case "$BIN" in
    /*) abs_bin="$BIN" ;;
    *) abs_bin="$PWD/$BIN" ;;
esac
repo="$PWD"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM
pass=0
fail=0
ok() { echo "PASS $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }

if ! command -v git >/dev/null 2>&1; then
    echo "SKIP git-packages (git not found)"
    exit 0
fi

git_init() {
    git -C "$1" init -q
    git -C "$1" config user.email "upi-test@example.com"
    git -C "$1" config user.name "Upi Test"
    git -C "$1" config commit.gpgsign false
}

# Build a local greet repository with two commits and a v1 tag on the first.
src="$tmp/greet-src"
mkdir -p "$src"
cp "$repo/packages/greet/upi-package.json" "$repo/packages/greet/greet.upi" "$src/"
git_init "$src"
git -C "$src" add .
git -C "$src" commit -q -m "greet v1"
git -C "$src" tag v1
printf '\n# second commit, still valid Upi\n' >> "$src/greet.upi"
git -C "$src" add .
git -C "$src" commit -q -m "greet v2"
url="file://$src"

proj="$tmp/app"
mkdir -p "$proj"
cd "$proj"
"$abs_bin" init gitdemo >/dev/null

# Unpinned file:// install records HEAD (the second commit).
if "$abs_bin" install "$url" >"$tmp/install-head.out" 2>"$tmp/err" && \
   grep -q 'installed greet 0.1.0' "$tmp/install-head.out" && \
   grep -q 'locked greet at commit ' "$tmp/install-head.out" && \
   test -f upi-lock.json && \
   grep -q '"source": "file://'"$src"'"' upi-lock.json && \
   grep -q '"sha256": "' upi-lock.json && \
   grep -q '"commit": "' upi-lock.json; then
    ok git-install-file-url
else
    bad git-install-file-url
    cat "$tmp/install-head.out" "$tmp/err" upi-lock.json 2>/dev/null || true
fi

head_commit=$(git -C "$src" rev-parse HEAD)
if grep -q "$head_commit" upi-lock.json; then
    ok git-lock-records-head
else
    bad git-lock-records-head
    cat upi-lock.json
fi

# Pinned tag must check out the first commit, not HEAD.
"$abs_bin" remove greet >/dev/null
if "$abs_bin" install "$url#v1" >"$tmp/install-pin.out" 2>"$tmp/err" && \
   grep -q '"ref": "v1"' upi-lock.json; then
    pin_commit=$(git -C "$src" rev-parse v1)
    if grep -q "$pin_commit" upi-lock.json && \
       ! grep -q "$head_commit" upi-lock.json; then
        ok git-install-pinned-ref
    else
        bad git-install-pinned-ref
        cat upi-lock.json
    fi
else
    bad git-install-pinned-ref
    cat "$tmp/install-pin.out" "$tmp/err" 2>/dev/null || true
fi

printf 'use "greet"\nshow greet "lopan"\n' > main.upi
if "$abs_bin" main.upi >"$tmp/run.out" 2>"$tmp/err" && \
   [ "$(cat "$tmp/run.out")" = "Hello lopan" ]; then
    ok git-install-and-use
else
    bad git-install-and-use
    cat "$tmp/run.out" "$tmp/err" 2>/dev/null || true
fi

# Reproducible reinstall from the lockfile after wiping modules.
lock_before=$(cat upi-lock.json)
rm -rf upi_modules
if "$abs_bin" install >"$tmp/reinstall.out" 2>"$tmp/err" && \
   [ "$(cat upi-lock.json)" = "$lock_before" ] && \
   "$abs_bin" main.upi >"$tmp/run2.out" 2>>"$tmp/err" && \
   [ "$(cat "$tmp/run2.out")" = "Hello lopan" ]; then
    ok git-reinstall-from-lockfile
else
    bad git-reinstall-from-lockfile
    cat "$tmp/reinstall.out" "$tmp/err" 2>/dev/null || true
fi

# Tampered installed files must fail a lockfile reinstall.
printf 'to greet name:\n    give "tampered"\n' > upi_modules/greet/greet.upi
if "$abs_bin" install >"$tmp/tamper.out" 2>"$tmp/tamper.err"; then
    bad git-tamper-installed
    cat "$tmp/tamper.out"
else
    if grep -q "tampered with" "$tmp/tamper.err"; then
        ok git-tamper-installed
    else
        bad git-tamper-installed
        cat "$tmp/tamper.err"
    fi
fi

# Restore a clean tree, then tamper the lockfile hash.
rm -rf upi_modules
"$abs_bin" install >/dev/null
rm -rf upi_modules
python3 - <<'PY'
from pathlib import Path
p = Path("upi-lock.json")
text = p.read_text()
# Flip the first hex digit of the sha256 value.
import re
def flip(m):
    h = m.group(1)
    first = "0" if h[0] != "0" else "1"
    return '"sha256": "%s%s"' % (first, h[1:])
p.write_text(re.sub(r'"sha256": "([0-9a-f]{64})"', flip, text, count=1))
PY
if "$abs_bin" install >"$tmp/badlock.out" 2>"$tmp/badlock.err"; then
    bad git-tamper-lockfile
else
    if grep -q "integrity check" "$tmp/badlock.err"; then
        ok git-tamper-lockfile
    else
        bad git-tamper-lockfile
        cat "$tmp/badlock.err"
    fi
fi

# Local directory and registry installs still work, and write a hash lock.
localproj="$tmp/local"
mkdir -p "$localproj"
cd "$localproj"
if "$abs_bin" install "$repo/packages/greet" >"$tmp/local.out" 2>"$tmp/err" && \
   grep -q 'installed greet 0.1.0' "$tmp/local.out" && \
   grep -q '"sha256": "' upi-lock.json && \
   UPI_REGISTRY="$repo/packages" "$abs_bin" install mathx >"$tmp/reg.out" 2>>"$tmp/err" && \
   grep -q 'installed mathx 0.1.0' "$tmp/reg.out"; then
    printf 'use "greet"\nuse "mathx"\nshow greet "lopan"\nshow clamp(15, 0, 10)\n' > main.upi
    if "$abs_bin" main.upi >"$tmp/local-run.out" 2>>"$tmp/err" && \
       [ "$(cat "$tmp/local-run.out")" = "Hello lopan
10" ]; then
        ok git-local-and-registry-still-work
    else
        bad git-local-and-registry-still-work
        cat "$tmp/local-run.out" "$tmp/err" 2>/dev/null || true
    fi
else
    bad git-local-and-registry-still-work
    cat "$tmp/local.out" "$tmp/reg.out" "$tmp/err" 2>/dev/null || true
fi

# A missing ref is a clear error.
fresh="$tmp/fresh"
mkdir -p "$fresh"
cd "$fresh"
if "$abs_bin" install "$url#no-such-ref" >"$tmp/badref.out" 2>"$tmp/badref.err"; then
    bad git-missing-ref
else
    if grep -q "cannot check out" "$tmp/badref.err"; then
        ok git-missing-ref
    else
        bad git-missing-ref
        cat "$tmp/badref.err"
    fi
fi

echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
