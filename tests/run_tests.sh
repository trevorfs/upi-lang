#!/bin/sh
# Run every tests/*.upi against its .out (expected stdout).
# If a .err file exists, the program must fail and stderr must contain it.
set -u
cd "$(dirname "$0")/.."
BIN="${1:-native/upi}"
pass=0; fail=0
for src in tests/*.upi; do
  for mode in vm tree; do
    name=$(basename "$src" .upi)
    out=$(mktemp); err=$(mktemp)
    if [ "$mode" = tree ]; then set -- --tree "$src"; else set -- "$src"; fi
    if "$BIN" "$@" >"$out" 2>"$err"; then code=0; else code=$?; fi
    ok=1
    cmp -s "$out" "tests/$name.out" || ok=0
    if [ -f "tests/$name.err" ]; then
        [ "$code" -ne 0 ] || ok=0
        grep -qF "$(cat "tests/$name.err")" "$err" || ok=0
    else
        [ "$code" -eq 0 ] || ok=0
    fi
    if [ "$ok" -eq 1 ]; then echo "PASS $name-$mode"; pass=$((pass+1));
    else echo "FAIL $name-$mode (exit $code)"; echo "--- stdout"; cat "$out"; echo "--- stderr"; cat "$err"; fail=$((fail+1)); fi
    rm -f "$out" "$err"
  done
done
# Generated scaling tests: programs, lists, strings, records, and
# functions grow past the old fixed ceilings.
tmp=$(mktemp -d)
awk 'BEGIN{for(i=1;i<=300;i++) printf "let v%d be %d\n", i, i; print "show v300"}' > "$tmp/many-vars.upi"
if [ "$("$BIN" "$tmp/many-vars.upi")" = "300" ]; then echo "PASS many-vars-300"; pass=$((pass+1)); else echo "FAIL many-vars-300"; fail=$((fail+1)); fi
awk 'BEGIN{for(i=1;i<=5000;i++) printf "let v%d be %d\n", i, i; print "show v5000"}' > "$tmp/many-vars-5000.upi"
if [ "$("$BIN" "$tmp/many-vars-5000.upi")" = "5000" ] && [ "$("$BIN" --tree "$tmp/many-vars-5000.upi")" = "5000" ]; then echo "PASS many-vars-5000"; pass=$((pass+1)); else echo "FAIL many-vars-5000"; fail=$((fail+1)); fi
awk 'BEGIN{s=""; for(i=0;i<300;i++) s=s "x"; printf "show \"%s\"\n", s}' > "$tmp/long-string.upi"
if [ "$("$BIN" "$tmp/long-string.upi" | wc -c)" -eq 301 ]; then echo "PASS long-string-300"; pass=$((pass+1)); else echo "FAIL long-string-300"; fail=$((fail+1)); fi
awk 'BEGIN{s=""; for(i=0;i<2000;i++) s=s "x"; printf "show \"%s\"\n", s}' > "$tmp/long-literal.upi"
if [ "$("$BIN" "$tmp/long-literal.upi" | wc -c)" -eq 2001 ]; then echo "PASS long-literal-2000"; pass=$((pass+1)); else echo "FAIL long-literal-2000"; fail=$((fail+1)); fi
# Concatenation past the old 262144 string cap, in VM and --tree mode.
awk 'BEGIN{s=""; for(i=0;i<100;i++) s=s "x"; printf "let page be \"\"\nrepeat 6000 times:\n    let page be page + \"%s\"\nshow length of page\n", s}' > "$tmp/big-string.upi"
if [ "$("$BIN" "$tmp/big-string.upi")" = "600000" ] && [ "$("$BIN" --tree "$tmp/big-string.upi")" = "600000" ]; then echo "PASS big-string-600000"; pass=$((pass+1)); else echo "FAIL big-string-600000"; fail=$((fail+1)); fi
printf 'let xs be empty list\nlet i be 0\nwhile i < 20000:\n    add i to xs\n    let i be i + 1\nshow length of xs then item 20000 of xs\n' > "$tmp/big-list.upi"
if [ "$("$BIN" "$tmp/big-list.upi")" = "20000 19999" ] && [ "$("$BIN" --tree "$tmp/big-list.upi")" = "20000 19999" ]; then echo "PASS big-list-20000"; pass=$((pass+1)); else echo "FAIL big-list-20000"; fail=$((fail+1)); fi
printf 'let r be empty record\nlet i be 0\nwhile i < 2000:\n    set field (text of i) of r to i\n    let i be i + 1\nshow length of r then field "1999" of r\n' > "$tmp/big-record.upi"
if [ "$("$BIN" "$tmp/big-record.upi")" = "2000 1999" ]; then echo "PASS big-record-2000"; pass=$((pass+1)); else echo "FAIL big-record-2000"; fail=$((fail+1)); fi
awk 'BEGIN{for(i=0;i<320;i++) printf "to f%d:\n    give %d\n", i, i; print "show f319"}' > "$tmp/many-funcs.upi"
if [ "$("$BIN" "$tmp/many-funcs.upi")" = "319" ]; then echo "PASS many-funcs-320"; pass=$((pass+1)); else echo "FAIL many-funcs-320"; fail=$((fail+1)); fi
# HTTP tests against a local server on 127.0.0.1 (tests/http_server.py):
# GET, POST text, POST JSON, custom headers, redirect, chunked body, and
# a 404 as a normal result. No external network is touched. The same
# program also runs under --tree; VM and tree output must be identical.
if command -v python3 >/dev/null 2>&1; then
    python3 tests/http_server.py >"$tmp/http-port" 2>"$tmp/http-server-err" &
    http_pid=$!
    port=""
    tries=0
    while [ "$tries" -lt 50 ]; do
        if [ -s "$tmp/http-port" ]; then port=$(cat "$tmp/http-port"); break; fi
        tries=$((tries+1))
        sleep 0.1
    done
    if [ -z "$port" ]; then
        echo "FAIL http-local (server did not start)"; cat "$tmp/http-server-err"; fail=$((fail+1))
    else
        cat > "$tmp/http-local.upi" <<EOF
let reply be http get "http://127.0.0.1:$port/hello"
show field "status" of reply then field "ok" of reply then field "body" of reply
show field "x-upi-test" of field "headers" of reply
let data be parse json field "body" of http get "http://127.0.0.1:$port/json"
show field "name" of data then field "age" of data
let echo be http post "http://127.0.0.1:$port/echo" with "hello lopan"
show field "body" of echo
let user be record with name "lopan" and age 30
let saved be http post json "http://127.0.0.1:$port/echo-json" with user
show field "status" of saved then field "body" of saved
let moved be http get "http://127.0.0.1:$port/redirect"
show field "body" of moved
let chunked be http get "http://127.0.0.1:$port/chunked"
show field "body" of chunked
let missing be http get "http://127.0.0.1:$port/nope"
show field "status" of missing then field "ok" of missing then field "body" of missing
let headed be http get "http://127.0.0.1:$port/headers" with headers (record with "X-From-Upi" "yes")
show field "body" of headed
let queried be http get "http://127.0.0.1:$port/query?name=lopan&n=2"
show field "status" of queried then field "ok" of queried then field "body" of queried
let accept be http get "http://127.0.0.1:$port/hello" with headers (record with Accept "application/json")
show field "status" of accept then field "ok" of accept
EOF
        cat > "$tmp/http-local.out" <<'EOF'
200 1 hello from http
yes
lopan 30
POST text/plain; charset=utf-8 hello lopan
201 {"name":"lopan","age":30}
hello from http
chunked body
404 0 not here
yes
200 1 name=lopan&n=2
200 1
EOF
        if "$BIN" "$tmp/http-local.upi" >"$tmp/http-vm.out" 2>"$tmp/err" && cmp -s "$tmp/http-vm.out" "$tmp/http-local.out"; then
            echo "PASS http-local"; pass=$((pass+1))
        else
            echo "FAIL http-local"; cat "$tmp/http-vm.out"; cat "$tmp/err"; fail=$((fail+1))
        fi
        if "$BIN" --tree "$tmp/http-local.upi" >"$tmp/http-tree.out" 2>"$tmp/err" && cmp -s "$tmp/http-tree.out" "$tmp/http-local.out"; then
            echo "PASS http-local-tree"; pass=$((pass+1))
        else
            echo "FAIL http-local-tree"; cat "$tmp/http-tree.out"; cat "$tmp/err"; fail=$((fail+1))
        fi
        printf 'let reply be http get "http://127.0.0.1:%s/big-ok"\nshow length of field "body" of reply\n' "$port" > "$tmp/http-big-ok.upi"
        if [ "$("$BIN" "$tmp/http-big-ok.upi" 2>"$tmp/err")" = "100000" ]; then
            echo "PASS http-big-body-ok"; pass=$((pass+1))
        else
            echo "FAIL http-big-body-ok"; cat "$tmp/err"; fail=$((fail+1))
        fi
        printf 'let reply be http get "http://127.0.0.1:%s/big"\nshow length of field "body" of reply\n' "$port" > "$tmp/http-big.upi"
        if [ "$("$BIN" "$tmp/http-big.upi" 2>"$tmp/err")" = "300000" ]; then
            echo "PASS http-big-body-300000"; pass=$((pass+1))
        else
            echo "FAIL http-big-body-300000"; cat "$tmp/err"; fail=$((fail+1))
        fi
    fi
    kill "$http_pid" 2>/dev/null
    wait "$http_pid" 2>/dev/null
    closed_port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    printf 'let reply be http get "http://127.0.0.1:%s/hello"\nshow field "body" of reply\n' "$closed_port" > "$tmp/http-refused.upi"
    if "$BIN" "$tmp/http-refused.upi" >"$tmp/out" 2>"$tmp/err"; then
        echo "FAIL http-connect-error (no error)"; fail=$((fail+1))
    elif grep -q "cannot connect to 127.0.0.1" "$tmp/err"; then
        echo "PASS http-connect-error"; pass=$((pass+1))
    else
        echo "FAIL http-connect-error (wrong error)"; cat "$tmp/err"; fail=$((fail+1))
    fi
else
    echo "SKIP http-local (python3 not found)"
fi
# Website server tests: examples/website.upi serves on an ephemeral
# 127.0.0.1 port (argument 0); tests/website_check.py checks GET /,
# /about, /api JSON, POST /echo, 404, HEAD, and a 600000-character
# body, in VM and --tree mode. No external network.
if command -v python3 >/dev/null 2>&1; then
    if python3 tests/website_check.py "$BIN" examples/website.upi >"$tmp/out" 2>"$tmp/err"; then
        echo "PASS website-local"; pass=$((pass+1))
    else
        echo "FAIL website-local"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
    fi
    if python3 tests/website_check.py "$BIN" examples/website.upi --tree >"$tmp/out" 2>"$tmp/err"; then
        echo "PASS website-local-tree"; pass=$((pass+1))
    else
        echo "FAIL website-local-tree"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
    fi
    if python3 tests/website_error_check.py "$BIN" >"$tmp/out" 2>"$tmp/err" && python3 tests/website_error_check.py "$BIN" --tree >>"$tmp/out" 2>>"$tmp/err"; then
        echo "PASS website-handler-error-500"; pass=$((pass+1))
    else
        echo "FAIL website-handler-error-500"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
    fi
else
    echo "SKIP website-local (python3 not found)"
fi
# HTTPS tests, all local: a throwaway CA and certificates are generated
# in $tmp (deleted below, nothing is committed), and local TLS servers
# run on 127.0.0.1. Checks: a verified GET/POST/redirect in VM and
# --tree mode, an untrusted certificate, a wrong-host certificate, a
# refused https -> http downgrade redirect, TLS spoken to a plain HTTP
# server, and a bad UPI_CA_FILE. No external network is touched. In a
# build without TLS, https must fail clearly instead of downgrading.
if "$BIN" --version | grep -q 'https)'; then
    if command -v python3 >/dev/null 2>&1 && command -v openssl >/dev/null 2>&1; then
        tls="$tmp/tls"; mkdir -p "$tls"
        openssl req -x509 -newkey rsa:2048 -nodes -keyout "$tls/ca.key" \
            -out "$tls/ca.pem" -days 2 -subj "/CN=Upi Test CA" \
            -addext "basicConstraints=critical,CA:TRUE" \
            -addext "keyUsage=critical,keyCertSign,cRLSign" \
            >/dev/null 2>"$tls/openssl-err"
        openssl req -newkey rsa:2048 -nodes -keyout "$tls/server.key" \
            -out "$tls/server.csr" -subj "/CN=127.0.0.1" \
            >/dev/null 2>>"$tls/openssl-err"
        printf 'subjectAltName=IP:127.0.0.1,DNS:localhost\nextendedKeyUsage=serverAuth\n' \
            > "$tls/server-ext.cnf"
        openssl x509 -req -in "$tls/server.csr" -CA "$tls/ca.pem" \
            -CAkey "$tls/ca.key" -CAcreateserial -out "$tls/server.pem" \
            -days 2 -extfile "$tls/server-ext.cnf" \
            >/dev/null 2>>"$tls/openssl-err"
        openssl req -newkey rsa:2048 -nodes -keyout "$tls/wrong.key" \
            -out "$tls/wrong.csr" -subj "/CN=wrong.example.invalid" \
            >/dev/null 2>>"$tls/openssl-err"
        printf 'subjectAltName=DNS:wrong.example.invalid\nextendedKeyUsage=serverAuth\n' \
            > "$tls/wrong-ext.cnf"
        openssl x509 -req -in "$tls/wrong.csr" -CA "$tls/ca.pem" \
            -CAkey "$tls/ca.key" -CAcreateserial -out "$tls/wrong.pem" \
            -days 2 -extfile "$tls/wrong-ext.cnf" \
            >/dev/null 2>>"$tls/openssl-err"
        start_test_server() {
            _pf=$1; shift
            python3 tests/http_server.py "$@" >"$_pf" 2>"$_pf.err" &
            server_pid=$!
            server_port=""; _t=0
            while [ "$_t" -lt 50 ]; do
                if [ -s "$_pf" ]; then server_port=$(cat "$_pf"); break; fi
                _t=$((_t+1)); sleep 0.1
            done
        }
        if [ ! -s "$tls/server.pem" ] || [ ! -s "$tls/wrong.pem" ]; then
            echo "FAIL https-setup (certificate generation)"; cat "$tls/openssl-err"; fail=$((fail+1))
        else
            start_test_server "$tls/https-port" --tls-cert "$tls/server.pem" \
                --tls-key "$tls/server.key" \
                --downgrade-target "http://127.0.0.1/hello"
            https_pid=$server_pid; https_port=$server_port
            if [ -z "$https_port" ]; then
                echo "FAIL https-local (server did not start)"; cat "$tls/https-port.err"; fail=$((fail+1))
            else
                cat > "$tmp/https-local.upi" <<EOF
let reply be http get "https://127.0.0.1:$https_port/hello"
show field "status" of reply then field "ok" of reply then field "body" of reply
let user be record with name "lopan" and age 30
let saved be http post json "https://127.0.0.1:$https_port/echo-json" with user
show field "status" of saved then field "body" of saved
let moved be http get "https://127.0.0.1:$https_port/redirect-scheme-relative"
show field "body" of moved
let missing be http get "https://127.0.0.1:$https_port/nope"
show field "status" of missing then field "ok" of missing then field "body" of missing
EOF
                cat > "$tmp/https-local.out" <<'EOF'
200 1 hello from http
201 {"name":"lopan","age":30}
hello from http
404 0 not here
EOF
                if UPI_CA_FILE="$tls/ca.pem" "$BIN" "$tmp/https-local.upi" >"$tmp/https-vm.out" 2>"$tmp/err" && cmp -s "$tmp/https-vm.out" "$tmp/https-local.out"; then
                    echo "PASS https-local"; pass=$((pass+1))
                else
                    echo "FAIL https-local"; cat "$tmp/https-vm.out"; cat "$tmp/err"; fail=$((fail+1))
                fi
                if UPI_CA_FILE="$tls/ca.pem" "$BIN" --tree "$tmp/https-local.upi" >"$tmp/https-tree.out" 2>"$tmp/err" && cmp -s "$tmp/https-tree.out" "$tmp/https-local.out"; then
                    echo "PASS https-local-tree"; pass=$((pass+1))
                else
                    echo "FAIL https-local-tree"; cat "$tmp/https-tree.out"; cat "$tmp/err"; fail=$((fail+1))
                fi
                printf 'let reply be http get "https://127.0.0.1:%s/hello"\nshow field "body" of reply\n' "$https_port" > "$tmp/https-one.upi"
                if env -u UPI_CA_FILE "$BIN" "$tmp/https-one.upi" >"$tmp/out" 2>"$tmp/err"; then
                    echo "FAIL https-untrusted-cert-error (no error)"; fail=$((fail+1))
                elif grep -q "https certificate verification failed" "$tmp/err"; then
                    echo "PASS https-untrusted-cert-error"; pass=$((pass+1))
                else
                    echo "FAIL https-untrusted-cert-error (wrong error)"; cat "$tmp/err"; fail=$((fail+1))
                fi
                printf 'let reply be http get "https://127.0.0.1:%s/downgrade"\nshow field "body" of reply\n' "$https_port" > "$tmp/https-down.upi"
                if UPI_CA_FILE="$tls/ca.pem" "$BIN" "$tmp/https-down.upi" >"$tmp/out" 2>"$tmp/err"; then
                    echo "FAIL https-downgrade-redirect-error (no error)"; fail=$((fail+1))
                elif grep -q "refusing to follow a redirect from https to http" "$tmp/err"; then
                    echo "PASS https-downgrade-redirect-error"; pass=$((pass+1))
                else
                    echo "FAIL https-downgrade-redirect-error (wrong error)"; cat "$tmp/err"; fail=$((fail+1))
                fi
                if UPI_CA_FILE="$tmp/no-such-ca.pem" "$BIN" "$tmp/https-one.upi" >"$tmp/out" 2>"$tmp/err"; then
                    echo "FAIL https-bad-ca-file-error (no error)"; fail=$((fail+1))
                elif grep -q "cannot load CA certificates from UPI_CA_FILE" "$tmp/err"; then
                    echo "PASS https-bad-ca-file-error"; pass=$((pass+1))
                else
                    echo "FAIL https-bad-ca-file-error (wrong error)"; cat "$tmp/err"; fail=$((fail+1))
                fi
            fi
            kill "$https_pid" 2>/dev/null; wait "$https_pid" 2>/dev/null
            start_test_server "$tls/wrong-port" --tls-cert "$tls/wrong.pem" \
                --tls-key "$tls/wrong.key"
            wrong_pid=$server_pid; wrong_port=$server_port
            if [ -z "$wrong_port" ]; then
                echo "FAIL https-wrong-host-error (server did not start)"; cat "$tls/wrong-port.err"; fail=$((fail+1))
            else
                printf 'let reply be http get "https://127.0.0.1:%s/hello"\nshow field "body" of reply\n' "$wrong_port" > "$tmp/https-wrong.upi"
                if UPI_CA_FILE="$tls/ca.pem" "$BIN" "$tmp/https-wrong.upi" >"$tmp/out" 2>"$tmp/err"; then
                    echo "FAIL https-wrong-host-error (no error)"; fail=$((fail+1))
                elif grep -q "https certificate verification failed" "$tmp/err"; then
                    echo "PASS https-wrong-host-error"; pass=$((pass+1))
                else
                    echo "FAIL https-wrong-host-error (wrong error)"; cat "$tmp/err"; fail=$((fail+1))
                fi
            fi
            kill "$wrong_pid" 2>/dev/null; wait "$wrong_pid" 2>/dev/null
            start_test_server "$tls/plain-port"
            plain_pid=$server_pid; plain_port=$server_port
            if [ -z "$plain_port" ]; then
                echo "FAIL https-to-plain-http-error (server did not start)"; cat "$tls/plain-port.err"; fail=$((fail+1))
            else
                printf 'let reply be http get "https://127.0.0.1:%s/hello"\nshow field "body" of reply\n' "$plain_port" > "$tmp/https-plain.upi"
                if UPI_CA_FILE="$tls/ca.pem" "$BIN" "$tmp/https-plain.upi" >"$tmp/out" 2>"$tmp/err"; then
                    echo "FAIL https-to-plain-http-error (no error)"; fail=$((fail+1))
                elif grep -q "https handshake failed" "$tmp/err"; then
                    echo "PASS https-to-plain-http-error"; pass=$((pass+1))
                else
                    echo "FAIL https-to-plain-http-error (wrong error)"; cat "$tmp/err"; fail=$((fail+1))
                fi
            fi
            kill "$plain_pid" 2>/dev/null; wait "$plain_pid" 2>/dev/null
        fi
    else
        echo "SKIP https-local (python3 or openssl not found)"
    fi
else
    printf 'let reply be http get "https://127.0.0.1/hello"\nshow field "body" of reply\n' > "$tmp/https-no-tls.upi"
    if "$BIN" "$tmp/https-no-tls.upi" >"$tmp/out" 2>"$tmp/err"; then
        echo "FAIL https-no-tls-clear-error (no error)"; fail=$((fail+1))
    elif grep -q "https is not supported in this build (built without TLS)" "$tmp/err"; then
        echo "PASS https-no-tls-clear-error"; pass=$((pass+1))
    else
        echo "FAIL https-no-tls-clear-error (wrong error)"; cat "$tmp/err"; fail=$((fail+1))
    fi
fi
# Package manager tests in a throwaway project under $tmp: init,
# install from a local directory, list, use, install by name from a
# local registry (UPI_REGISTRY), remove, a missing package error, and
# program arguments. No network is touched.
repo="$PWD"
case "$BIN" in
    /*) abs_bin="$BIN" ;;
    *) abs_bin="$repo/$BIN" ;;
esac
proj="$tmp/project"; mkdir -p "$proj"
if (cd "$proj" && "$abs_bin" init demo >init.out 2>err && \
    "$abs_bin" main.upi >>init.out 2>>err) && \
   grep -q 'created upi.json and main.upi' "$proj/init.out" && \
   grep -q 'Hello from Upi' "$proj/init.out"; then
    echo "PASS package-init"; pass=$((pass+1))
else
    echo "FAIL package-init"; cat "$proj/init.out" "$proj/err" 2>/dev/null; fail=$((fail+1))
fi
printf 'use "greet"\nshow greet "lopan"\nshow shout "lopan"\n' > "$proj/main.upi"
if (cd "$proj" && "$abs_bin" install "$repo/packages/greet" >install.out 2>err && \
    "$abs_bin" main.upi >run.out 2>>err && \
    "$abs_bin" --tree main.upi >run-tree.out 2>>err) && \
   grep -q 'installed greet 0.1.0 into upi_modules/greet' "$proj/install.out" && \
   [ "$(cat "$proj/run.out")" = "Hello lopan
HELLO LOPAN" ] && cmp -s "$proj/run.out" "$proj/run-tree.out" && \
   grep -q '"greet": "0.1.0"' "$proj/upi.json"; then
    echo "PASS package-install-and-use"; pass=$((pass+1))
else
    echo "FAIL package-install-and-use"; cat "$proj/install.out" "$proj/run.out" "$proj/err" 2>/dev/null; fail=$((fail+1))
fi
if (cd "$proj" && "$abs_bin" packages >list.out 2>err && \
    "$abs_bin" remove greet >remove.out 2>>err) && \
   [ "$(cat "$proj/list.out")" = "greet 0.1.0" ] && \
   grep -q 'removed greet' "$proj/remove.out" && \
   ! grep -q '"greet"' "$proj/upi.json"; then
    echo "PASS package-list-and-remove"; pass=$((pass+1))
else
    echo "FAIL package-list-and-remove"; cat "$proj/list.out" "$proj/remove.out" "$proj/err" 2>/dev/null; fail=$((fail+1))
fi
printf 'use "mathx"\nshow clamp(15, 0, 10)\nshow average list of 10 and 20 and 30\n' > "$proj/main.upi"
if (cd "$proj" && UPI_REGISTRY="$repo/packages" "$abs_bin" install mathx >install2.out 2>err && \
    "$abs_bin" main.upi >run2.out 2>>err) && \
   grep -q 'installed mathx 0.1.0' "$proj/install2.out" && \
   [ "$(cat "$proj/run2.out")" = "10
20" ]; then
    echo "PASS package-registry-install"; pass=$((pass+1))
else
    echo "FAIL package-registry-install"; cat "$proj/install2.out" "$proj/run2.out" "$proj/err" 2>/dev/null; fail=$((fail+1))
fi
printf 'use "nosuchpackage"\nshow 1\n' > "$proj/main.upi"
if (cd "$proj" && "$abs_bin" main.upi >out 2>err); then
    echo "FAIL use-missing-package-error (no error)"; fail=$((fail+1))
elif grep -q "cannot find package 'nosuchpackage'" "$proj/err"; then
    echo "PASS use-missing-package-error"; pass=$((pass+1))
else
    echo "FAIL use-missing-package-error (wrong error)"; cat "$proj/err"; fail=$((fail+1))
fi
if sh tests/git_packages.sh "$abs_bin" >"$tmp/gitpkg.out" 2>"$tmp/gitpkg.err" && \
   grep -q "0 failed" "$tmp/gitpkg.out"; then
    echo "PASS git-packages"; pass=$((pass+1))
else
    echo "FAIL git-packages"; cat "$tmp/gitpkg.out" "$tmp/gitpkg.err"; fail=$((fail+1))
fi
printf 'show arguments\nshow item 2 of arguments\n' > "$proj/main.upi"
if (cd "$proj" && "$abs_bin" main.upi one two >args.out 2>err && \
    "$abs_bin" --tree main.upi one two >args-tree.out 2>>err) && \
   [ "$(cat "$proj/args.out")" = '["one", "two"]
two' ] && cmp -s "$proj/args.out" "$proj/args-tree.out"; then
    echo "PASS program-arguments"; pass=$((pass+1))
else
    echo "FAIL program-arguments"; cat "$proj/args.out" "$proj/err" 2>/dev/null; fail=$((fail+1))
fi
# Beginner examples must print exactly their .out, in VM and --tree mode.
for src in examples/beginner/*.upi; do
    name=$(basename "$src" .upi)
    if "$BIN" "$src" >"$tmp/beginner.out" 2>"$tmp/err" && \
       cmp -s "$tmp/beginner.out" "examples/beginner/$name.out" && \
       "$BIN" --tree "$src" >"$tmp/beginner-tree.out" 2>>"$tmp/err" && \
       cmp -s "$tmp/beginner.out" "$tmp/beginner-tree.out"; then
        echo "PASS beginner-$name"; pass=$((pass+1))
    else
        echo "FAIL beginner-$name"; cat "$tmp/beginner.out" "$tmp/err" 2>/dev/null; fail=$((fail+1))
    fi
done
printf 'show "before"\nexit with 3\nshow "after"\n' > "$tmp/exit.upi"
"$BIN" "$tmp/exit.upi" >"$tmp/exit.out" 2>"$tmp/err"; code_vm=$?
"$BIN" --tree "$tmp/exit.upi" >"$tmp/exit-tree.out" 2>>"$tmp/err"; code_tree=$?
if [ "$code_vm" -eq 3 ] && [ "$code_tree" -eq 3 ] && \
   [ "$(cat "$tmp/exit.out")" = "before" ] && \
   cmp -s "$tmp/exit.out" "$tmp/exit-tree.out"; then
    echo "PASS exit-code"; pass=$((pass+1))
else
    echo "FAIL exit-code (vm=$code_vm tree=$code_tree)"; cat "$tmp/exit.out" "$tmp/err"; fail=$((fail+1))
fi
# Self-hosting compiler (written in Upi) compiles the full language
# to C; the compiled program must print exactly what the native
# interpreter prints, for lists, records/JSON, dates, files,
# packages, variadic functions, and HTTP. Then the fixpoint check:
# the compiler compiles itself, and the self-compiled compiler must
# produce byte-identical C. Finally the bootstrap seed
# (selfhost/bootstrap.c, generated C shipped in the repo) must
# reproduce itself and compile a program, with no interpreter.
if command -v cc >/dev/null 2>&1; then
    for src in examples/hello.upi examples/fib.upi examples/balance.upi \
               examples/lists.upi examples/text.upi examples/json.upi \
               examples/date.upi examples/variadic.upi \
               examples/expense-tracker.upi \
               examples/beginner/02-numbers.upi \
               examples/beginner/03-choices.upi \
               examples/beginner/04-loops.upi \
               examples/beginner/05-lists.upi \
               examples/beginner/06-functions.upi \
               examples/beginner/07-text.upi \
               examples/beginner/08-json.upi \
               examples/beginner/09-dates.upi \
               examples/beginner/10-packages.upi \
               tests/12-lists.upi tests/21-json.upi \
               tests/24-date-time.upi tests/31-variadic.upi \
               tests/39-try-otherwise.upi tests/50-try-consistency.upi \
               tests/51-json-edges.upi tests/52-regex.upi; do
        name=$(basename "$src" .upi)
        if "$BIN" selfhost/compiler.upi "$src" "$tmp/self.c" >"$tmp/self-compile.out" 2>"$tmp/err" && \
           cc -O2 -o "$tmp/self" "$tmp/self.c" -lm 2>>"$tmp/err" && \
           "$tmp/self" >"$tmp/self.out" 2>>"$tmp/err" && \
           "$BIN" "$src" >"$tmp/native.out" 2>>"$tmp/err" && \
           cmp -s "$tmp/self.out" "$tmp/native.out"; then
            echo "PASS selfhost-$name"; pass=$((pass+1))
        else
            echo "FAIL selfhost-$name"; cat "$tmp/self.out" "$tmp/err" 2>/dev/null; fail=$((fail+1))
        fi
    done
    printf 'show nosuchvariable\n' > "$tmp/unknown.upi"
    if "$BIN" selfhost/compiler.upi "$tmp/unknown.upi" "$tmp/unknown.c" >"$tmp/out" 2>"$tmp/err"; then
        echo "FAIL selfhost-unknown-name-error (no error)"; fail=$((fail+1))
    elif grep -q "unknown name 'nosuchvariable'" "$tmp/out"; then
        echo "PASS selfhost-unknown-name-error"; pass=$((pass+1))
    else
        echo "FAIL selfhost-unknown-name-error (wrong error)"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
    fi
    # Compiled package program: install greet into a throwaway
    # project, compile its main.upi (which uses the package), run it.
    pkgproj="$tmp/pkgproj"; mkdir -p "$pkgproj"
    printf 'use "greet"\nshow greet "lopan"\nshow shout "lopan"\n' > "$pkgproj/main.upi"
    if (cd "$pkgproj" && "$abs_bin" install "$repo/packages/greet" >install.out 2>err && \
        "$abs_bin" "$repo/selfhost/compiler.upi" main.upi main.c >compile.out 2>>err && \
        cc -O2 -o main main.c -lm 2>>err && ./main >run.out 2>>err) && \
       [ "$(cat "$pkgproj/run.out")" = "Hello lopan
HELLO LOPAN" ]; then
        echo "PASS selfhost-package"; pass=$((pass+1))
    else
        echo "FAIL selfhost-package"; cat "$pkgproj/run.out" "$pkgproj/err" 2>/dev/null; fail=$((fail+1))
    fi
    # Compiled HTTP program against the local test server. The
    # generated C links OpenSSL, so only run this in an https build.
    if "$BIN" --version | grep -q 'https)' && command -v python3 >/dev/null 2>&1; then
        python3 tests/http_server.py >"$tmp/self-http-port" 2>"$tmp/err" &
        self_http_pid=$!
        self_port=""; _t=0
        while [ "$_t" -lt 50 ]; do
            if [ -s "$tmp/self-http-port" ]; then self_port=$(cat "$tmp/self-http-port"); break; fi
            _t=$((_t+1)); sleep 0.1
        done
        if [ -z "$self_port" ]; then
            echo "FAIL selfhost-http (server did not start)"; fail=$((fail+1))
        else
            cat > "$tmp/self-http.upi" <<EOF
let reply be http get "http://127.0.0.1:$self_port/hello"
show field "status" of reply then field "body" of reply
let user be record with name "lopan" and age 30
let saved be http post json "http://127.0.0.1:$self_port/echo-json" with user
show field "status" of saved then field "body" of saved
EOF
            if "$BIN" selfhost/compiler.upi "$tmp/self-http.upi" "$tmp/self-http.c" >"$tmp/out" 2>"$tmp/err" && \
               cc -O2 -o "$tmp/self-http" "$tmp/self-http.c" -lm -lssl -lcrypto 2>>"$tmp/err" && \
               "$tmp/self-http" >"$tmp/self-http.out" 2>>"$tmp/err" && \
               [ "$(cat "$tmp/self-http.out")" = '200 hello from http
201 {"name":"lopan","age":30}' ]; then
                echo "PASS selfhost-http"; pass=$((pass+1))
            else
                echo "FAIL selfhost-http"; cat "$tmp/self-http.out" "$tmp/err" 2>/dev/null; fail=$((fail+1))
            fi
        fi
        kill "$self_http_pid" 2>/dev/null; wait "$self_http_pid" 2>/dev/null
    fi
    # Fixpoint: compiler compiles itself; the result compiles the
    # compiler again to byte-identical C.
    if "$BIN" selfhost/compiler.upi selfhost/compiler.upi "$tmp/stage1.c" >"$tmp/out" 2>"$tmp/err" && \
       cc -O2 -o "$tmp/stage1" "$tmp/stage1.c" -lm 2>>"$tmp/err" && \
       "$tmp/stage1" selfhost/compiler.upi "$tmp/stage2.c" >>"$tmp/out" 2>>"$tmp/err" && \
       cmp -s "$tmp/stage1.c" "$tmp/stage2.c"; then
        echo "PASS selfhost-fixpoint"; pass=$((pass+1))
    else
        echo "FAIL selfhost-fixpoint"; cat "$tmp/out" "$tmp/err" 2>/dev/null; fail=$((fail+1))
    fi
    # Bootstrap seed: shipped generated C builds a compiler with only
    # a C compiler; it must reproduce itself byte-identically and
    # compile a program to the same output as the interpreter.
    if cc -O2 -o "$tmp/boot" selfhost/bootstrap.c -lm 2>"$tmp/err" && \
       "$tmp/boot" selfhost/compiler.upi "$tmp/boot.c" >"$tmp/out" 2>>"$tmp/err" && \
       cmp -s selfhost/bootstrap.c "$tmp/boot.c" && \
       "$tmp/boot" examples/hello.upi "$tmp/boot-hello.c" >>"$tmp/out" 2>>"$tmp/err" && \
       cc -O2 -o "$tmp/boot-hello" "$tmp/boot-hello.c" -lm 2>>"$tmp/err" && \
       "$tmp/boot-hello" >"$tmp/boot-hello.out" 2>>"$tmp/err" && \
       "$BIN" examples/hello.upi >"$tmp/native.out" 2>>"$tmp/err" && \
       cmp -s "$tmp/boot-hello.out" "$tmp/native.out"; then
        echo "PASS selfhost-bootstrap"; pass=$((pass+1))
    else
        echo "FAIL selfhost-bootstrap"; cat "$tmp/out" "$tmp/err" 2>/dev/null; fail=$((fail+1))
    fi
else
    echo "SKIP selfhost (no C compiler found)"
fi
# upi check: parses+compiles without running (no side effects),
# syntax errors fail, style problems warn. upi fmt: idempotent,
# --check reports, --write fixes, text/comments untouched.
printf 'write "no" to file "%s/check-side.txt"\nshow 1\n' "$tmp" > "$tmp/check-side.upi"
if "$BIN" check "$tmp/check-side.upi" >"$tmp/out" 2>"$tmp/err" && \
   grep -q "^ok " "$tmp/out" && [ ! -e "$tmp/check-side.txt" ]; then
    echo "PASS check-no-side-effects"; pass=$((pass+1))
else
    echo "FAIL check-no-side-effects"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
fi
printf 'when 5 > :\n    show 1\n' > "$tmp/check-bad.upi"
if "$BIN" check "$tmp/check-bad.upi" >"$tmp/out" 2>"$tmp/err"; then
    echo "FAIL check-syntax-error (no error)"; fail=$((fail+1))
elif grep -q "error line 1" "$tmp/err"; then
    echo "PASS check-syntax-error"; pass=$((pass+1))
else
    echo "FAIL check-syntax-error"; cat "$tmp/err"; fail=$((fail+1))
fi
printf 'to add a and b:\n\tgive a + b   \n\n\nshow add(2,3)  # keep  this\nshow "a  b"\n' > "$tmp/fmt.upi"
printf 'to add a and b:\n    give a + b\n\nshow add(2, 3) # keep  this\nshow "a  b"\n' > "$tmp/fmt.expected"
if "$BIN" fmt "$tmp/fmt.upi" > "$tmp/fmt.out" && cmp -s "$tmp/fmt.out" "$tmp/fmt.expected" && \
   "$BIN" fmt "$tmp/fmt.out" > "$tmp/fmt2.out" && cmp -s "$tmp/fmt.out" "$tmp/fmt2.out"; then
    echo "PASS fmt-idempotent"; pass=$((pass+1))
else
    echo "FAIL fmt-idempotent"; diff "$tmp/fmt.expected" "$tmp/fmt.out"; fail=$((fail+1))
fi
if "$BIN" fmt --check "$tmp/fmt.upi" >"$tmp/out" 2>"$tmp/err"; then
    echo "FAIL fmt-check-reports (exit 0)"; fail=$((fail+1))
elif "$BIN" fmt --write "$tmp/fmt.upi" >"$tmp/out" 2>"$tmp/err" && \
     "$BIN" fmt --check "$tmp/fmt.upi" >>"$tmp/out" 2>>"$tmp/err"; then
    echo "PASS fmt-check-and-write"; pass=$((pass+1))
else
    echo "FAIL fmt-check-and-write"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
fi
fmt_ok=1
for src in examples/*.upi stdlib/*.upi; do
    "$BIN" fmt --check "$src" >/dev/null 2>&1 || { echo "FAIL fmt-clean $src"; fmt_ok=0; }
done
if [ "$fmt_ok" -eq 1 ]; then echo "PASS fmt-examples-clean"; pass=$((pass+1)); else fail=$((fail+1)); fi
printf 'show 1\000show 2\n' > "$tmp/binary.upi"
if timeout 5 "$BIN" fmt "$tmp/binary.upi" >"$tmp/out" 2>"$tmp/err"; then
    echo "FAIL fmt-binary-rejected"; fail=$((fail+1))
else
    echo "PASS fmt-binary-rejected"; pass=$((pass+1))
fi
printf 'show 1' > "$tmp/no-newline.upi"
if timeout 5 "$BIN" fmt "$tmp/no-newline.upi" >"$tmp/out" 2>"$tmp/err" && [ "$(cat "$tmp/out")" = "show 1" ]; then
    echo "PASS fmt-no-newline"; pass=$((pass+1))
else
    echo "FAIL fmt-no-newline"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
fi
# Standard library examples: test helpers exit 0, cli parsing with
# real arguments, http router called directly (no serving).
if "$BIN" examples/stdlib-test.upi >"$tmp/out" 2>"$tmp/err" && \
   grep -q "summary: 6 passed, 0 failed" "$tmp/out"; then
    echo "PASS stdlib-test-example"; pass=$((pass+1))
else
    echo "FAIL stdlib-test-example"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
fi
if "$BIN" examples/stdlib-cli.upi --verbose --name=lopan notes.txt --port 8080 draft.txt >"$tmp/out" 2>"$tmp/err" && \
   grep -q 'files: \["notes.txt", "draft.txt"\]' "$tmp/out" && \
   grep -q "name: lopan" "$tmp/out"; then
    echo "PASS stdlib-cli-example"; pass=$((pass+1))
else
    echo "FAIL stdlib-cli-example"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
fi
if "$BIN" examples/stdlib-http.upi >"$tmp/out" 2>"$tmp/err" && \
   grep -q "GET /api -> 200 application/json" "$tmp/out" && \
   grep -q "GET /nope -> 404" "$tmp/out"; then
    echo "PASS stdlib-http-example"; pass=$((pass+1))
else
    echo "FAIL stdlib-http-example"; cat "$tmp/out" "$tmp/err"; fail=$((fail+1))
fi
# v0.7: upi check reports type errors; stack traces carry columns;
# the language server answers diagnostics, hover, and definition.
printf 'let n as number be "x"\n' > "$tmp/check-type.upi"
if "$BIN" check "$tmp/check-type.upi" >"$tmp/out" 2>"$tmp/err"; then
    echo "FAIL check-type-mismatch (no error)"; fail=$((fail+1))
elif grep -q "type mismatch" "$tmp/err" && grep -q "column" "$tmp/err"; then
    echo "PASS check-type-mismatch"; pass=$((pass+1))
else
    echo "FAIL check-type-mismatch"; cat "$tmp/err"; fail=$((fail+1))
fi
printf 'let n as integer be 1\n' > "$tmp/check-unk.upi"
if "$BIN" check "$tmp/check-unk.upi" >"$tmp/out" 2>"$tmp/err"; then
    echo "FAIL check-unknown-type (no error)"; fail=$((fail+1))
elif grep -q "unknown type" "$tmp/err"; then
    echo "PASS check-unknown-type"; pass=$((pass+1))
else
    echo "FAIL check-unknown-type"; cat "$tmp/err"; fail=$((fail+1))
fi
printf 'to inner:\n    give 1 / 0\nto outer:\n    give inner\nshow outer\n' > "$tmp/stack.upi"
if "$BIN" "$tmp/stack.upi" >"$tmp/out" 2>"$tmp/err"; then
    echo "FAIL stack-column-vm (no error)"; fail=$((fail+1))
elif grep -q "called from inner at line 4 column" "$tmp/err" && \
     grep -q "called from outer at line 5 column" "$tmp/err"; then
    echo "PASS stack-column-vm"; pass=$((pass+1))
else
    echo "FAIL stack-column-vm"; cat "$tmp/err"; fail=$((fail+1))
fi
if "$BIN" --tree "$tmp/stack.upi" >"$tmp/out" 2>"$tmp/err"; then
    echo "FAIL stack-column-tree (no error)"; fail=$((fail+1))
elif grep -q "called from inner at line 4 column" "$tmp/err" && \
     grep -q "called from outer at line 5 column" "$tmp/err"; then
    echo "PASS stack-column-tree"; pass=$((pass+1))
else
    echo "FAIL stack-column-tree"; cat "$tmp/err"; fail=$((fail+1))
fi
if command -v node >/dev/null 2>&1; then
    if node tests/lsp_test.js >"$tmp/lsp.out" 2>"$tmp/lsp.err" && grep -q "0 failed" "$tmp/lsp.out"; then
        echo "PASS lsp-protocol"; pass=$((pass+1))
    else
        echo "FAIL lsp-protocol"; cat "$tmp/lsp.out" "$tmp/lsp.err"; fail=$((fail+1))
    fi
else
    echo "SKIP lsp-protocol (node not found)"
fi
# Concurrent website requests, async HTTP, and upi build.
if command -v python3 >/dev/null 2>&1; then
    python3 - "$BIN" <<'PY' >"$tmp/conc.out" 2>"$tmp/conc.err"
import subprocess, sys, threading, urllib.request, re
binary = sys.argv[1]
proc = subprocess.Popen([binary, "examples/website.upi", "0"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
line = proc.stdout.readline()
port = int(re.search(r":(\d+)/", line).group(1))
ok = []
def hit(path):
    with urllib.request.urlopen("http://127.0.0.1:%d%s" % (port, path), timeout=5) as r:
        ok.append(r.status == 200)
threads = [threading.Thread(target=hit, args=(p,)) for p in ["/", "/about", "/api"] * 6]
for t in threads: t.start()
for t in threads: t.join()
proc.terminate(); proc.wait(timeout=5)
assert len(ok) == 18 and all(ok)
print("concurrent website ok")
PY
    if grep -q "concurrent website ok" "$tmp/conc.out"; then echo "PASS website-concurrent"; pass=$((pass+1));
    else echo "FAIL website-concurrent"; cat "$tmp/conc.out" "$tmp/conc.err"; fail=$((fail+1)); fi
    python3 tests/http_server.py >"$tmp/async-port" 2>"$tmp/async-err" &
    async_pid=$!
    aport=""; _t=0
    while [ "$_t" -lt 50 ]; do
        if [ -s "$tmp/async-port" ]; then aport=$(cat "$tmp/async-port"); break; fi
        _t=$((_t+1)); sleep 0.1
    done
    if [ -n "$aport" ]; then
        cat > "$tmp/async.upi" <<EOF
wait 0.01
let urls be list of "http://127.0.0.1:$aport/hello" and "http://127.0.0.1:$aport/json"
let replies be http get all urls
show length of replies then field "body" of item 1 of replies
let job be start http get "http://127.0.0.1:$aport/hello"
show field "body" of finish job
EOF
        if [ "$("$BIN" "$tmp/async.upi")" = "2 hello from http
hello from http" ] && [ "$("$BIN" --tree "$tmp/async.upi")" = "2 hello from http
hello from http" ]; then
            echo "PASS async-http"; pass=$((pass+1))
        else
            echo "FAIL async-http"; "$BIN" "$tmp/async.upi"; fail=$((fail+1))
        fi
    else
        echo "FAIL async-http (server did not start)"; fail=$((fail+1))
    fi
    kill "$async_pid" 2>/dev/null; wait "$async_pid" 2>/dev/null
fi
if command -v cc >/dev/null 2>&1; then
    if "$BIN" build examples/hello.upi -o "$tmp/hello-built" >"$tmp/out" 2>"$tmp/err" && \
       "$tmp/hello-built" >"$tmp/built.out" && "$BIN" examples/hello.upi >"$tmp/native.out" && \
       cmp -s "$tmp/built.out" "$tmp/native.out"; then
        echo "PASS upi-build-hello"; pass=$((pass+1))
    else
        echo "FAIL upi-build-hello"; cat "$tmp/err" "$tmp/built.out"; fail=$((fail+1))
    fi
    if "$BIN" build examples/fib.upi -o "$tmp/fib-built" >"$tmp/out" 2>"$tmp/err" && \
       "$tmp/fib-built" >"$tmp/built.out" && "$BIN" examples/fib.upi >"$tmp/native.out" && \
       cmp -s "$tmp/built.out" "$tmp/native.out"; then
        echo "PASS upi-build-fib"; pass=$((pass+1))
    else
        echo "FAIL upi-build-fib"; cat "$tmp/err"; fail=$((fail+1))
    fi
    if "$BIN" build examples/typed.upi -o "$tmp/typed-built" >"$tmp/out" 2>"$tmp/err" && \
       "$tmp/typed-built" >"$tmp/built.out" && "$BIN" examples/typed.upi >"$tmp/native.out" && \
       cmp -s "$tmp/built.out" "$tmp/native.out"; then
        echo "PASS upi-build-typed"; pass=$((pass+1))
    else
        echo "FAIL upi-build-typed"; cat "$tmp/err"; fail=$((fail+1))
    fi
    cat > "$tmp/loop1m.upi" <<'EOF'
let n as number be 0
let acc as number be 0
while n < 1000000:
    let acc be acc + n
    let n be n + 1
show acc
EOF
    if "$BIN" build "$tmp/loop1m.upi" -o "$tmp/loop1m" >"$tmp/out" 2>"$tmp/err" && \
       [ "$("$tmp/loop1m")" = "499999500000" ]; then
        echo "PASS upi-build-loop-1m"; pass=$((pass+1))
    else
        echo "FAIL upi-build-loop-1m"; cat "$tmp/err"; fail=$((fail+1))
    fi
    cat > "$tmp/fib28.upi" <<'EOF'
to fib n as number giving number:
    when n < 2:
        give n
    give fib(n - 1) + fib(n - 2)
show fib 28
EOF
    if "$BIN" build "$tmp/fib28.upi" -o "$tmp/fib28" >"$tmp/out" 2>"$tmp/err" && \
       [ "$("$tmp/fib28")" = "317811" ] && [ "$("$BIN" "$tmp/fib28.upi")" = "317811" ]; then
        echo "PASS upi-build-fib28"; pass=$((pass+1))
    else
        echo "FAIL upi-build-fib28"; cat "$tmp/err"; fail=$((fail+1))
    fi
    if gcc -O1 -fsanitize=address,undefined -o "$tmp/hello-asan" \
         $(UPI_KEEP_C=1 "$BIN" build examples/hello.upi -o "$tmp/hello-keep" 2>"$tmp/keep.err" >/dev/null; awk '/kept/{print $2}' "$tmp/keep.err") \
         native/upi_rt.c -Inative -lm -pthread 2>"$tmp/asan-build.err" && \
       ASAN_OPTIONS=detect_leaks=1 "$tmp/hello-asan" >"$tmp/asan.out" 2>"$tmp/asan.err" && \
       grep -q "Hello lopan" "$tmp/asan.out"; then
        echo "PASS upi-build-asan"; pass=$((pass+1))
    else
        echo "FAIL upi-build-asan"; cat "$tmp/asan-build.err" "$tmp/asan.err"; fail=$((fail+1))
    fi
    if "$BIN" build tests/61-typed-build.upi -o "$tmp/typed-build" >"$tmp/out" 2>"$tmp/err" && \
       "$tmp/typed-build" >"$tmp/built.out" && "$BIN" tests/61-typed-build.upi >"$tmp/native.out" && \
       cmp -s "$tmp/built.out" "$tmp/native.out" && \
       cmp -s "$tmp/built.out" tests/61-typed-build.out; then
        echo "PASS upi-build-typed-regression"; pass=$((pass+1))
    else
        echo "FAIL upi-build-typed-regression"; cat "$tmp/err" "$tmp/built.out"; fail=$((fail+1))
    fi
    if "$BIN" build tests/60-byte.upi -o "$tmp/byte-built" >"$tmp/out" 2>"$tmp/err" && \
       "$tmp/byte-built" >"$tmp/built.out" && cmp -s "$tmp/built.out" tests/60-byte.out; then
        echo "PASS upi-build-byte"; pass=$((pass+1))
    else
        echo "FAIL upi-build-byte"; cat "$tmp/err" "$tmp/built.out"; fail=$((fail+1))
    fi
    # Standalone release-style build: copied binary, cwd /tmp, no source tree.
    stand=$(mktemp -d)
    cp "$abs_bin" "$stand/upi"
    cp examples/hello.upi "$stand/hello.upi"
    if (cd /tmp && "$stand/upi" build "$stand/hello.upi" -o "$stand/hello-built") >"$tmp/out" 2>"$tmp/err" && \
       "$stand/hello-built" >"$tmp/built.out" && grep -q "Hello lopan" "$tmp/built.out"; then
        echo "PASS upi-build-standalone-tmp"; pass=$((pass+1))
    else
        echo "FAIL upi-build-standalone-tmp"; cat "$tmp/err" "$tmp/built.out"; fail=$((fail+1))
    fi
    rm -rf "$stand"
    cat > "$tmp/partition-bench.upi" <<'EOF'
to partition n as number giving number:
    let dp as list of number be empty list
    let i as number be 0
    while i <= n:
        add 0 to dp
        let i be i + 1
    set item 1 of dp to 1
    let k as number be 1
    while k <= n:
        let j as number be k
        while j <= n:
            set item (j + 1) of dp to (item (j + 1) of dp) + (item (j - k + 1) of dp)
            let j be j + 1
        let k be k + 1
    give item (n + 1) of dp
show partition 256
EOF
    if "$BIN" build "$tmp/partition-bench.upi" -o "$tmp/partition-built" >"$tmp/out" 2>"$tmp/err" && \
       [ "$("$tmp/partition-built")" = "365749566870782" ] && \
       [ "$("$BIN" "$tmp/partition-bench.upi")" = "365749566870782" ]; then
        vm_t=$(python3 -c 'import subprocess,time,sys
t=time.perf_counter(); subprocess.check_call(sys.argv[1:], stdout=subprocess.DEVNULL); print(time.perf_counter()-t)' "$BIN" "$tmp/partition-bench.upi")
        bd_t=$(python3 -c 'import subprocess,time,sys
t=time.perf_counter(); subprocess.check_call(sys.argv[1:], stdout=subprocess.DEVNULL); print(time.perf_counter()-t)' "$tmp/partition-built")
        echo "upi-build-partition-bench vm=${vm_t}s build=${bd_t}s"
        if python3 -c "import sys; sys.exit(0 if float('$bd_t') < float('$vm_t') else 1)"; then
            echo "PASS upi-build-faster-than-vm"; pass=$((pass+1))
        else
            echo "FAIL upi-build-faster-than-vm (build $bd_t vm $vm_t)"; fail=$((fail+1))
        fi
    else
        echo "FAIL upi-build-partition-bench"; cat "$tmp/err"; fail=$((fail+1))
    fi
fi
# v1.0 compatibility and showcase smoke tests.
if sh tests/v1_compat.sh "$abs_bin" >"$tmp/v1.out" 2>"$tmp/v1.err" && \
   grep -q "0 failed" "$tmp/v1.out"; then
    echo "PASS v1-compat"; pass=$((pass+1))
else
    echo "FAIL v1-compat"; cat "$tmp/v1.out" "$tmp/v1.err"; fail=$((fail+1))
fi
if sh tests/showcase.sh "$abs_bin" >"$tmp/show.out" 2>"$tmp/show.err" && \
   grep -q "0 failed" "$tmp/show.out"; then
    echo "PASS showcase"; pass=$((pass+1))
else
    echo "FAIL showcase"; cat "$tmp/show.out" "$tmp/show.err"; fail=$((fail+1))
fi
# Date add-to-loop must not leak TimeBox allocations. Built with ASan so
# the sanitize CI job fails if a future overwrite forgets to free.
if gcc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
     -o "$tmp/upi-date-asan" native/upi.c -lm -pthread 2>"$tmp/date-asan-build.err"; then
    leak_ok=1
    for mode in vm tree; do
        if [ "$mode" = tree ]; then set -- --tree tests/63-date-add-loop.upi
        else set -- tests/63-date-add-loop.upi
        fi
        if ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
           UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
           "$tmp/upi-date-asan" "$@" >"$tmp/date-asan.out" 2>"$tmp/date-asan.err" && \
           cmp -s "$tmp/date-asan.out" tests/63-date-add-loop.out; then
            :
        else
            leak_ok=0
            echo "--- date-add-loop leak check ($mode)"
            cat "$tmp/date-asan.out" "$tmp/date-asan.err"
        fi
    done
    if [ "$leak_ok" -eq 1 ]; then
        echo "PASS date-add-loop-asan-leaks"; pass=$((pass+1))
    else
        echo "FAIL date-add-loop-asan-leaks"; fail=$((fail+1))
    fi
else
    echo "FAIL date-add-loop-asan-leaks"; cat "$tmp/date-asan-build.err"; fail=$((fail+1))
fi
rm -rf "$tmp"
rm -f tests/file-test.txt
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
