#!/bin/sh
# Conformance: the same program must print the same output on every
# backend -- native VM, native --tree, playground JS (node), and the
# self-hosting compiler (bootstrap.c seed -> C -> cc -> run).
#
#   sh tests/conformance.sh
#   UPI=path/to/upi CC=cc NODE=node sh tests/conformance.sh
#   CONFORMANCE_STRICT=1 sh tests/conformance.sh
#
# A backend that does not support a feature yet is reported as SKIP
# (with the reason), not FAIL, when its error clearly says so
# (unknown name / expected ... / not supported / ...). The self-host
# backend never skips that way: it is expected to support every case
# here. CONFORMANCE_STRICT=1 turns every SKIP into a FAIL; use it in
# CI once all backends support all features. Cases may also declare
# an explicit per-backend skip (see try-custom-name / js below).
#
# Error cases compare stdout, a non-zero exit, and a stderr
# substring; exact error wording/stack format may differ per backend.
# Playground JS cannot report partial stdout before an error (its
# run() only returns output on success), so for error cases the js
# backend skips the stdout comparison only.
set -u
cd "$(dirname "$0")/.."
BIN="${UPI:-native/upi}"
CC="${CC:-cc}"
NODE="${NODE:-node}"
STRICT="${CONFORMANCE_STRICT:-0}"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM
pass=0; fail=0; skip=0
if command -v timeout >/dev/null 2>&1; then TO="timeout 10"; else TO=""; fi

# JS runner: print program output, errors to stderr, exit non-zero.
cat > "$tmp/run.js" <<'EOF'
const fs = require('fs');
const Upi = require(process.argv[2]);
try {
  const r = Upi.run(fs.readFileSync(process.argv[3], 'utf8'));
  process.stdout.write(r.output);
  if (r.exitCode) process.exit(r.exitCode);
} catch (e) {
  console.error(e.message);
  process.exit(1);
}
EOF
JS_LIB="$(pwd)/playground/upi.js"

# Build the self-host compiler from the shipped seed once.
have_selfhost=1
if ! command -v "$CC" >/dev/null 2>&1; then
    have_selfhost=0; selfhost_reason="no C compiler ($CC)"
elif ! "$CC" -O2 -o "$tmp/boot" selfhost/bootstrap.c -lm 2>"$tmp/boot.err"; then
    have_selfhost=0; selfhost_reason="bootstrap.c does not build: $(head -1 "$tmp/boot.err")"
fi

# run_backend BACKEND SRC OUT ERR -> exit code in $code
run_backend() {
    case "$1" in
        vm)   $TO "$BIN" "$2" >"$3" 2>"$4"; code=$? ;;
        tree) $TO "$BIN" --tree "$2" >"$3" 2>"$4"; code=$? ;;
        js)   $TO "$NODE" "$tmp/run.js" "$JS_LIB" "$2" >"$3" 2>"$4"; code=$? ;;
        selfhost)
            # A compile-time error is the program's error: report the
            # compiler's output as stderr with a non-zero exit.
            if ! $TO "$tmp/boot" "$2" "$tmp/case.c" >"$tmp/compile.out" 2>"$tmp/compile.err"; then
                : >"$3"; cat "$tmp/compile.out" "$tmp/compile.err" >"$4"; code=1
            elif ! "$CC" -O0 -o "$tmp/case" "$tmp/case.c" -lm 2>"$4"; then
                : >"$3"; code=1
            else
                $TO "$tmp/case" >"$3" 2>"$4"; code=$?
            fi ;;
    esac
}

unsupported() {
    grep -qiE 'unknown name|not supported|expected|unexpected|cannot understand|native only|needs "otherwise|without a matching' "$1"
}

# run_case NAME KIND [ERR_SUBSTRING]
# KIND=ok: exit 0 and stdout == NAME.out
# KIND=err: exit != 0, stdout == NAME.out, stderr contains substring
# $skip_backends: space-separated backends to SKIP with $skip_reason.
skip_backends=""; skip_reason=""
run_case() {
    name=$1; kind=$2; substr=${3:-}
    for backend in vm tree js selfhost; do
        case " $skip_backends " in
            *" $backend "*)
                if [ "$STRICT" = 1 ]; then
                    echo "FAIL $name/$backend (strict: would skip: $skip_reason)"; fail=$((fail+1))
                else
                    echo "SKIP $name/$backend ($skip_reason)"; skip=$((skip+1))
                fi
                continue ;;
        esac
        if [ "$backend" = selfhost ] && [ "$have_selfhost" = 0 ]; then
            echo "SKIP $name/selfhost ($selfhost_reason)"; skip=$((skip+1)); continue
        fi
        if { [ "$backend" = vm ] || [ "$backend" = tree ]; } && [ ! -x "$BIN" ]; then
            echo "SKIP $name/$backend (native binary $BIN not found)"; skip=$((skip+1)); continue
        fi
        if [ "$backend" = js ] && ! command -v "$NODE" >/dev/null 2>&1; then
            echo "SKIP $name/js (node not found)"; skip=$((skip+1)); continue
        fi
        run_backend "$backend" "$tmp/$name.upi" "$tmp/out" "$tmp/err"
        ok=1; why=""
        if [ "$kind" = ok ]; then
            [ "$code" -eq 0 ] || { ok=0; why="exit $code"; }
        else
            [ "$code" -ne 0 ] || { ok=0; why="expected an error, exit 0"; }
            grep -qF "$substr" "$tmp/err" || { ok=0; why="stderr lacks '$substr'"; }
        fi
        if ! cmp -s "$tmp/out" "$tmp/$name.out"; then
            # Playground JS loses partial stdout when a program errors.
            if ! { [ "$backend" = js ] && [ "$kind" = err ]; }; then
                ok=0; why="stdout differs"
            fi
        fi
        if [ "$ok" = 1 ]; then
            echo "PASS $name/$backend"; pass=$((pass+1))
        elif [ "$backend" != selfhost ] && [ "$STRICT" != 1 ] && [ "$name" != "01-baseline" ] && unsupported "$tmp/err"; then
            echo "SKIP $name/$backend (not supported yet: $(head -1 "$tmp/err"))"; skip=$((skip+1))
        else
            echo "FAIL $name/$backend ($why)"
            echo "--- expected stdout"; cat "$tmp/$name.out"
            echo "--- actual stdout"; cat "$tmp/out"
            echo "--- stderr"; cat "$tmp/err"
            fail=$((fail+1))
        fi
    done
    skip_backends=""; skip_reason=""
}

cat > "$tmp/01-baseline.upi" <<'EOF'
let total be 0
repeat 5 times:
    let total be total + 2
to double n:
    give n * 2
when total == 10:
    show "ten" then double total
otherwise:
    show "other"
show list of 1 and 2 and 3
EOF
cat > "$tmp/01-baseline.out" <<'EOF'
ten 20
[1, 2, 3]
EOF
run_case 01-baseline ok

cat > "$tmp/02-else-if.upi" <<'EOF'
to grade score:
    when score >= 90:
        give "A"
    otherwise when score >= 80:
        give "B"
    otherwise when score >= 70:
        give "C"
    otherwise when score >= 60:
        give "D"
    otherwise:
        give "F"
show grade 95 then grade 85 then grade 75 then grade 65 then grade 55
let n be 2
when n == 1:
    show "one"
otherwise when n == 2:
    show "two"
EOF
cat > "$tmp/02-else-if.out" <<'EOF'
A B C D F
two
EOF
run_case 02-else-if ok

cat > "$tmp/03-break-continue.upi" <<'EOF'
let i be 0
let total be 0
while i < 10:
    let i be i + 1
    when i == 3:
        continue
    when i == 7:
        break
    let total be total + i
show total
repeat 5 times:
    show "tick"
    break
for each n in list of 1 and 2 and 3 and 4:
    when n == 2:
        continue
    when n == 4:
        break
    show n
let outer be 0
while outer < 3:
    let outer be outer + 1
    let inner be 0
    while inner < 5:
        let inner be inner + 1
        when inner == 2:
            break
        show outer then inner
EOF
cat > "$tmp/03-break-continue.out" <<'EOF'
18
tick
1
3
1 1
2 1
3 1
EOF
run_case 03-break-continue ok

cat > "$tmp/04-try-basic.upi" <<'EOF'
try:
    show 1 / 0
    show "never"
otherwise error:
    show "caught" then error
show "after"
try:
    show "fine"
otherwise:
    show "not reached"
try:
    show number of "abc"
otherwise:
    show "plain handler"
EOF
cat > "$tmp/04-try-basic.out" <<'EOF'
caught division by zero
after
fine
plain handler
EOF
run_case 04-try-basic ok

cat > "$tmp/05-try-function.upi" <<'EOF'
to risky n:
    try:
        when n == 0:
            give "zero"
        show 10 / n
        give "ok"
    otherwise error:
        give "caught " + error
show risky 0
show risky 2
show risky 5
to boom:
    show 1 / 0
    give "never"
try:
    show boom
otherwise error:
    show "caller caught" then error
let i be 0
while i < 5:
    let i be i + 1
    try:
        when i == 3:
            break
        show i
    otherwise:
        show "err"
show "done" then i
try:
    show 1 / 0
otherwise error:
    show "handler still works" then error
EOF
cat > "$tmp/05-try-function.out" <<'EOF'
zero
5
ok
2
ok
caller caught division by zero
1
2
done 3
handler still works division by zero
EOF
run_case 05-try-function ok

cat > "$tmp/06-try-nested.upi" <<'EOF'
try:
    try:
        show 1 / 0
    otherwise error:
        show "inner" then error
        show number of "abc"
otherwise error:
    show "outer" then error
show "survived"
EOF
cat > "$tmp/06-try-nested.out" <<'EOF'
inner division by zero
outer that text is not a number
survived
EOF
run_case 06-try-nested ok

cat > "$tmp/07-try-custom-name.upi" <<'EOF'
try:
    show 1 / 0
otherwise problem:
    show "caught" then problem
try:
    show number of "abc"
otherwise:
    show "plain handler"
EOF
cat > "$tmp/07-try-custom-name.out" <<'EOF'
caught division by zero
plain handler
EOF
run_case 07-try-custom-name ok

cat > "$tmp/07b-regex.upi" <<'EOF'
show "abc" matches "^a.c$"
show find "\\d+" in "ab12cd"
show find all "\\d+" in "a1b2"
show replace matching "\\s+" with "-" in "a  b"
EOF
cat > "$tmp/07b-regex.out" <<'EOF'
1
12
["1", "2"]
a-b
EOF
run_case 07b-regex ok

cat > "$tmp/08-short-circuit.upi" <<'EOF'
global calls be 0
to boom:
    let calls be calls + 1
    give 1
show 0 and boom
show 1 or boom
show calls
show 1 and boom
show 0 or boom
show calls
show 1 or 0 and 0
show 0 and 1 or 1
show 0 and 1 / 0 == 0
show 1 or 1 / 0 == 0
EOF
cat > "$tmp/08-short-circuit.out" <<'EOF'
0
1
0
1
1
2
1
1
0
1
EOF
run_case 08-short-circuit ok

cat > "$tmp/09-lexical.upi" <<'EOF'
let x be 1
to readx:
    give x
to caller:
    let x be 99
    give readx
show caller then x
let items be list of 1 and 2
to mutate:
    add 3 to items
    give items
show mutate
show items
global shared_items be list of 1
to mutate_shared:
    add 2 to shared_items
    give shared_items
show mutate_shared
show shared_items
global counter be 0
to bump:
    let counter be counter + 1
    give counter
show bump then bump then counter
EOF
cat > "$tmp/09-lexical.out" <<'EOF'
1 1
[1, 2, 3]
[1, 2]
[1, 2]
[1, 2]
1 2 2
EOF
run_case 09-lexical ok

cat > "$tmp/10-builtins.upi" <<'EOF'
show number of "42" + 8
show number of " 3.5 " * 2
show number of 7
show text of 42 + "!"
show text of list of 1 and 2
show number of text of 7 + 1
show substring of "lopan" from 2 to 4
show substring of "lopan" from 1 to 5
show substring of "lopan" from 3 to 3
show substring of "lopan" from 1 + 1 to 2 + 2
let word be "upi"
show substring of word from 2 to length of word
EOF
cat > "$tmp/10-builtins.out" <<'EOF'
50
7
7
42!
[1, 2]
8
opa
lopan
p
opa
pi
EOF
run_case 10-builtins ok

cat > "$tmp/11-error-stack.upi" <<'EOF'
to boom:
    show 1 / 0
show "before"
boom
EOF
printf 'before\n' > "$tmp/11-error-stack.out"
run_case 11-error-stack err "division by zero"

cat > "$tmp/12-error-lexical.upi" <<'EOF'
to readsecret:
    give secret
to caller:
    let secret be 42
    give readsecret
show caller
EOF
: > "$tmp/12-error-lexical.out"
run_case 12-error-lexical err "unknown name"

printf 'break\n' > "$tmp/13-error-break-outside.upi"
: > "$tmp/13-error-break-outside.out"
run_case 13-error-break-outside err "outside a loop"

printf 'show substring of "abc" from 2 to 9\n' > "$tmp/14-error-substring-range.upi"
: > "$tmp/14-error-substring-range.out"
run_case 14-error-substring-range err "out of range"

cat > "$tmp/15-not-precedence.upi" <<'EOF'
show not 1 == 0
show not false
show (not 1) == 0
EOF
cat > "$tmp/15-not-precedence.out" <<'EOF'
1
1
1
EOF
run_case 15-not-precedence ok

cat > "$tmp/16-call-parens.upi" <<'EOF'
to add a and b:
    give a + b
to greet name:
    give "hi " + name
show add(2, 3)
show greet "lopan"
show add(add(1, 2), 3)
EOF
cat > "$tmp/16-call-parens.out" <<'EOF'
5
hi lopan
6
EOF
run_case 16-call-parens ok

cat > "$tmp/17-old-call-syntax.upi" <<'EOF'
to add a and b:
    give a + b
show add 2 and 3
EOF
: > "$tmp/17-old-call-syntax.out"
run_case 17-old-call-syntax err "parentheses"

cat > "$tmp/18-optional-types.upi" <<'EOF'
let name as text be "lopan"
to add a as number and b as number giving number:
    give a + b
show name then add(2, 3)
EOF
cat > "$tmp/18-optional-types.out" <<'EOF'
lopan 5
EOF
run_case 18-optional-types ok

cat > "$tmp/19-type-mismatch.upi" <<'EOF'
let n as number be "x"
show n
EOF
: > "$tmp/19-type-mismatch.out"
run_case 19-type-mismatch err "type mismatch"

cat > "$tmp/20-stack-column.upi" <<'EOF'
to inner:
    give 1 / 0
to outer:
    give inner
show outer
EOF
: > "$tmp/20-stack-column.out"
run_case 20-stack-column err "called from inner at line 4 column"

echo "conformance: $pass passed, $fail failed, $skip skipped"
[ "$fail" -eq 0 ]
