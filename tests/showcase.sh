#!/bin/sh
# Smoke-test the v1.0 showcase apps.
set -eu
cd "$(dirname "$0")/.."
BIN="${1:-native/upi}"
case "$BIN" in
    /*) abs_bin="$BIN" ;;
    *) abs_bin="$PWD/$BIN" ;;
esac
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM
pass=0
fail=0
ok() { echo "PASS $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }

notes="$tmp/notes.txt"
if "$abs_bin" examples/showcase/notes-cli/main.upi --file "$notes" add buy milk >"$tmp/add.out" && \
   grep -q "saved buy milk" "$tmp/add.out" && \
   "$abs_bin" examples/showcase/notes-cli/main.upi --file "$notes" list >"$tmp/list.out" && \
   grep -q "buy milk" "$tmp/list.out" && \
   [ "$("$abs_bin" examples/showcase/notes-cli/main.upi --file "$notes" count)" = "1" ]; then
    ok showcase-notes-cli
else
    bad showcase-notes-cli
    cat "$tmp/add.out" "$tmp/list.out" 2>/dev/null || true
fi

if command -v cc >/dev/null 2>&1; then
    if "$abs_bin" build examples/showcase/notes-cli/main.upi -o "$tmp/notes-bin" >"$tmp/build.out" 2>"$tmp/build.err" && \
       "$tmp/notes-bin" --file "$tmp/built-notes.txt" add "from binary" >"$tmp/built.out" && \
       grep -q "saved from binary" "$tmp/built.out"; then
        ok showcase-notes-build
    else
        bad showcase-notes-build
        cat "$tmp/build.err" "$tmp/built.out" 2>/dev/null || true
    fi
fi

if command -v python3 >/dev/null 2>&1; then
    "$abs_bin" examples/showcase/status-site/main.upi 0 >"$tmp/site.out" 2>"$tmp/site.err" &
    site_pid=$!
    port=""
    tries=0
    while [ "$tries" -lt 50 ]; do
        if [ -s "$tmp/site.out" ]; then
            port=$(python3 -c 'import re,sys; t=open(sys.argv[1]).read(); m=re.search(r":(\d+)/", t); print(m.group(1) if m else "")' "$tmp/site.out")
            [ -n "$port" ] && break
        fi
        tries=$((tries+1))
        sleep 0.1
    done
    if [ -n "$port" ] && python3 - "$port" <<'PY'
import json, sys, urllib.request
port = sys.argv[1]
home = urllib.request.urlopen("http://127.0.0.1:%s/" % port, timeout=5).read().decode()
api = urllib.request.urlopen("http://127.0.0.1:%s/api" % port, timeout=5)
body = json.loads(api.read().decode())
assert "Upi status" in home
assert body["name"] == "upi" and body["version"] == "1.0"
print("status site ok")
PY
    then
        ok showcase-status-site
    else
        bad showcase-status-site
        cat "$tmp/site.out" "$tmp/site.err" 2>/dev/null || true
    fi
    kill "$site_pid" 2>/dev/null || true
    wait "$site_pid" 2>/dev/null || true
fi

app="$tmp/greet-app"
mkdir -p "$app"
cp examples/showcase/greet-app/main.upi "$app/"
if (cd "$app" && "$abs_bin" install "$OLDPWD/packages/greet" >/dev/null && \
    "$abs_bin" main.upi >"$tmp/greet.out") && \
   [ "$(cat "$tmp/greet.out")" = "Hello lopan
HELLO UPI" ]; then
    ok showcase-greet-app
else
    bad showcase-greet-app
    cat "$tmp/greet.out" 2>/dev/null || true
fi

echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
