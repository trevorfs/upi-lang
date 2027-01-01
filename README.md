<p align="center"><img src="assets/logo-v2-1-black.svg" alt="Upi logo" width="160"></p>

# Upi

[![Written in Upi (self-hosted)](https://img.shields.io/badge/written%20in-Upi%20(self--hosted)-a3e635)](selfhost/compiler.upi)
[![Version 1.1.2](https://img.shields.io/badge/version-1.1.2-brightgreen)](CHANGELOG.md)
[![License MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)
[![Try the playground](https://img.shields.io/badge/try-playground-black)](https://trevorfs.github.io/upi-lang/)
[![VS Code extension](https://img.shields.io/badge/editor-VS%20Code%20extension-007acc)](tools/vscode-upi/)

**Upi 1.1.2** is a programming language that reads like plain English
sentences and compiles to a fast, single native binary. It is
batteries-included for automation, CLI tools, lightweight concurrent
servers, and small AI agent companions such as watchers, tool
servers, and guardrails.

**Try it in the browser:** [live playground](https://trevorfs.github.io/upi-lang/)
— no install needed. New here? Start with
[Getting started](docs/GETTING-STARTED.md) or the
[showcase apps](examples/showcase/).

```
let name be "lopan"
show "Hello" then name

to add a and b:
    give a + b

show add(2, 3)
```

Heavy loops on the bytecode VM run **2.10x–2.51x** faster than the
previous tree-walking executor (`loop-sum` 5,000,000 iterations:
0.705s vs 1.481s; `loop-arith` 2,000,000 iterations: 0.470s vs
1.181s). Absolute times vary by machine; see
[benchmarks/](benchmarks/README.md).

The Upi compiler is written in Upi itself
([`selfhost/compiler.upi`](selfhost/compiler.upi)); the interpreter
that runs it is C. GitHub's language bar still says C because Upi is
not in GitHub Linguist yet - the badge above is the honest label.

Core syntax is frozen: a program that runs on 1.0 keeps running on
later 1.x releases. See [docs/SPEC.md](docs/SPEC.md) for the
compatibility contract, [CONTRIBUTING.md](CONTRIBUTING.md), and
[CHANGELOG.md](CHANGELOG.md).

## Build and run

The native interpreter is written in C and compiles to a standalone binary.
It does not need Python at runtime. The whole program goes through a
tokenizer, then a recursive-descent parser that builds a statement and
expression AST; parsing has no side effects and syntax errors are reported
before anything runs. The AST is then compiled to bytecode and executed
by a stack VM, which runs heavy loops about 2.1-2.5x faster than the
previous tree-walking executor (see [benchmarks/](benchmarks/README.md)).
The old executor is still available as `./native/upi --tree file.upi`
for comparison; both produce identical output.

```sh
make
./native/upi examples/hello.upi
./tests/run_tests.sh
```

`make` builds with HTTPS support and needs the OpenSSL development
files (`libssl-dev` on Debian/Ubuntu, `openssl-devel` on Fedora,
`brew install openssl` on macOS, then
`make OPENSSL_PREFIX=$(brew --prefix openssl)`). Without OpenSSL,
`make TLS=0` builds an http-only binary: everything works except
`https://` URLs, which fail with a clear error and are never silently
downgraded to `http://`. The same builds by hand:

```sh
gcc -O2 -DUPI_WITH_TLS -o native/upi native/upi.c -lssl -lcrypto -lm
gcc -O2 -o native/upi native/upi.c -lm   # http-only, no OpenSSL
```

`upi.py` is the original Python prototype, kept for reference. The native
interpreter in `native/upi.c` is the current implementation.

## Value representation

Upi's runtime uses IEEE-754 NaN-boxing for its value representation, which
assumes heap pointers fit within 48 bits. Supported targets: x86-64 and
ARM64 with <=48-bit VA, and 32-bit targets (incl. wasm32). On platforms
with wider virtual addresses (e.g. x86-64 with 5-level paging / LA57, or
ARM64 with 52-bit VA), a pointer that exceeds the 48-bit range triggers a
runtime error ("pointer exceeds 48-bit NaN-boxing range") rather than
silent corruption.

## Install it, embed it, upgrade it

```sh
./install.sh     # -> ~/.local: bin/upi, lib/libupi.*, include/upi.h
upi --version
```

No sudo, no network, just a C compiler. Full details in
[docs/INSTALL.md](docs/INSTALL.md).

Prebuilt release binaries (Linux/macOS, x86_64/arm64, built by the
release workflow on a `v*` tag) need no compiler at all:

```sh
curl -fsSL https://raw.githubusercontent.com/trevorfs/upi-lang/main/install-release.sh | sh
upi check examples/hello.upi        # parse+compile, never runs it
upi fmt --check examples/hello.upi  # formatting check (fmt --write fixes)
```

Release binaries are built with TLS: `http://` and verified
`https://` both work. OpenSSL is linked statically, so the tarball
does not need a matching `libssl` install; the host still needs its
usual CA certificates (`UPI_CA_FILE` overrides the CA bundle).
`upi --version` prints `https` for these binaries. Build from source
with `make TLS=0` only if you want an http-only binary.
Standard library modules (`use "test"`, `use "cli"`, `use "http"`,
`use "mathx"`) are documented in [docs/STDLIB.md](docs/STDLIB.md).
Regex (`matches`, `find`, `extract`, `replace matching`) is built
into the language.
The formal language spec is [docs/SPEC.md](docs/SPEC.md). To run Upi inside your own
program instead of as a separate binary:

```c
#include <upi.h>
int status = upi_run_source("show \"Hello\" then \"world\"\n", 0, NULL);
```

Link with `pkg-config --cflags --libs upi`, vendor `native/upi.c`
with `-DUPI_NO_MAIN`, use CMake (`upi::upi`), or use the JavaScript
engine (`require('upi-lang')`, types in `index.d.ts`). Errors and
`exit with N` return a status code; they never kill your process.
See [docs/EMBEDDING.md](docs/EMBEDDING.md). Upgrading is running
`./install.sh` again from the newer source tree; your programs and
`upi_modules/` are never touched ([docs/UPGRADING.md](docs/UPGRADING.md)).

## Syntax

```
let name be "lopan"
show "Hello" then name

to add a and b:
    give a + b

show add(2, 3)

when 5 > 3:
    show "five wins"
otherwise:
    show "no"

repeat 3 times:
    show "Upi lives"

let guess be 0
while guess != 7:
    ask guess
show "correct"

let scores be list of 10 and 20 and 30
add 40 to scores
show length of scores then item 2 of scores
for each score in scores:
    show score

let name be "lopan"
show uppercase of name
when name contains "pan":
    show "yes"

let user be parse json "{\"name\": \"lopan\", \"age\": 30}"
show field "name" of user
set field "age" of user to 31
show json of user

let start be date "2026-12-28"
show start + 7 days
show weekday of start then days between start and today

let reply be http get "https://example.com/hello"
show field "status" of reply then field "body" of reply
let saved be http post json "http://127.0.0.1:8765/echo-json" with user

to handle request:
    give "<h1>Hello from Upi</h1>"
serve website on port 8080 with handle

write "hello\n" to file "note.txt"
append "second line\n" to file "note.txt"
let lines be read lines from file "note.txt"
show item 2 of lines
```

- Blocks are determined by indentation. Blank lines and `#` comment lines
  never end a block.
- Expressions support `+ - * / %`, comparisons `== != > < >= <=`,
  parentheses, unary minus, `not`, and text joined with `+`.
- Functions can have up to 8 parameters (`to name a and b and c:`).
  A 0-argument call is `tick` or `tick()`, a 1-argument call is
  `greet "lopan"` or `greet("lopan")`, and two or more arguments
  always use parentheses (`name(1, 2, 3)`). Recursion works, and
  parameters and local variables never leak into the caller.
- `give` returns from a function immediately.
- Lists: `list of 10 and 20`, `empty list`, `add 40 to scores`,
  `remove first from scores` (also `last`, `item N`),
  `set item 2 of scores to 99`, `length of scores`, `first of scores`,
  `last of scores`, `item 2 of scores` (items count from 1),
  `scores contains 30`, list joining with `+`, and
  `for each score in scores:`. Lists are copied on assignment, so
  changing a copy never changes the original.
- Text: `length of name`, `uppercase of name`, `lowercase of name`,
  `trim name`, `name contains "pan"`, `name starts with "lo"`,
  `name ends with "pan"`, `replace "lopan" with "upi" in name`,
  `split "a,b" by ","`, `join parts with ", "`,
  `first of name`, `last of name`, `item 2 of name`,
  `byte 2 of name` (byte/character code at a 1-based index).
- Records and JSON: `parse json text` turns JSON text into a value
  (objects become records, arrays become lists, `true`/`false` become
  `1`/`0`, `null` becomes `nothing`), `json of user` turns a value back
  into compact JSON text, and `field "name" of user` reads a field
  (nest it for nested objects). Build one with
  `record with name "lopan" and age 30` or `empty record`; change it
  with `set field "age" of user to 31` (a new field is added) and
  `remove field "age" from user`. Also `fields of user` (list of names,
  in order), `length of user`, `user contains "age"`,
  `for each key in user:` (walks field names), record joining with `+`
  (right side wins), and equality that ignores field order. Records
  are copied on assignment, like lists. Invalid JSON is a clear error
  with the character position; JSON numbers follow the same exact
  integer limit as Upi numbers.
- Dates and times (always UTC, so results never depend on the host
  timezone): `date "2026-12-28"` is that day at midnight,
  `moment "2026-12-28 20:55:18"` is a moment (also `"2026-12-28 20:55"`
  and `"2026-12-28T20:55:18Z"`), `now` is the current moment, and
  `today` is today at midnight UTC. A duration is a number of seconds
  written in words: `7 days`, `2 hours`, `30 minutes`, `1 weeks`
  (singular and plural both work), so `start + 7 days` and
  `meeting - 30 minutes` move a moment, subtracting two moments gives
  the seconds between them, and moments compare with `<`, `>`, `==`.
  Read parts back with `year of start`, `month of start`, `day of start`,
  `hour of meeting`, `minute of meeting`, `second of meeting`,
  `weekday of start` (like `"Monday"`), `month name of start`,
  `date of meeting` (`"2026-12-28"` text), `time of meeting`
  (`"20:55:18"` text), and `timestamp of start` (epoch seconds;
  `moment at timestamp 0` goes the other way). `days between start and
  deadline` (also `hours`, `minutes`, `seconds`, `weeks`) measures a
  gap. `add 7 days to start` moves a date variable in place. Real
  calendar dates only: `date "2026-02-30"` is a clear error, never
  silently rolled into March, and adding two dates is an error too.
  `json of start` writes an ISO text value like
  `"2026-12-28T00:00:00Z"`.
- HTTP/HTTPS (native only): `http get "https://example.com/hello"` and
  `http post "http://..." with "hello"` return a record with
  `field "status" of reply` (like `200`), `field "ok" of reply`
  (`1` for 200-299, else `0`), `field "body" of reply` (text), and
  `field "headers" of reply` (a record with lowercased field names, so
  `field "content-type" of field "headers" of reply`). A non-2xx status
  is a normal result, not an error, so programs can handle `404`
  themselves. `http post json "http://..." with user` sends a value as
  compact JSON with `Content-Type: application/json`; plain
  `http post ... with "text"` sends `text/plain`. Custom headers go in
  a record: `http get "http://..." with headers (record with Accept
  "application/json")`, or after a post body with
  `... with "hello" and headers (record with "X-Test" "yes")`.
  Redirects (301, 302, 303, 307, 308) are followed up to 5 times, and
  an `Authorization` header is never forwarded to a different host.
  HTTPS (TLS 1.2 or newer, in a TLS build) always verifies the server
  certificate against the system CA store and checks it matches the
  host name; a bad, expired, untrusted, or wrong-host certificate is a
  clear error, and there is no insecure mode. For a private CA, set
  the `UPI_CA_FILE` environment variable to its PEM file. A redirect
  from `https://` down to `http://` is refused, never a silent
  downgrade; a build without TLS (`make TLS=0`) rejects `https://`
  URLs the same way.
  The response body must fit an Upi string (262144 characters); a longer
  body is a clear error, never silent truncation. Requests time out
  after 10 seconds. The playground cannot make HTTP requests and says
  so with a clear error.
- Websites (native only): `serve website on port 8080 with handle`
  serves HTTP from an ordinary Upi handler function. The handler gets
  a request record (`method`, `path`, `query`, `body`, `headers`) and
  gives back HTML text or a record with `status`, `body`, `type`, and
  `headers`. It binds `127.0.0.1` by default; add `at "0.0.0.0"` to
  listen on every interface. This is a small sequential server:
  262144-character text bodies, no HTTPS server, authentication, static
  files, or concurrency yet. See `examples/website.upi`.
- Packages and modules (native only): a top-level `use "greet"` line
  loads a package installed in `upi_modules/greet`, a `greet.upi`
  file next to the program, or `stdlib/greet.upi`; each file is
  loaded once, so cycles are harmless. `use "lib/helpers.upi"` loads
  a plain relative file. Manage packages with the binary itself:
  `upi init [name]` creates `upi.json` and `main.upi`,
  `upi install ./path/to/package` installs a local package directory,
  `upi install greet` installs by name from a local registry
  directory (`$UPI_REGISTRY`, default `./registry`),
  `upi install https://...` or `file://...` clones a Git package
  (optional `#ref`), `upi install` with no arguments reinstalls from
  `upi-lock.json` and verifies SHA-256 hashes, `upi packages`
  lists what is installed, and `upi remove greet` removes it.
  Installing copies the package into `./upi_modules/` and records it
  in `./upi.json` and `./upi-lock.json`. A package is a directory with `upi-package.json`
  (`{"name": "greet", "version": "0.1.0", "main": "greet.upi"}`) and
  its `.upi` files; see `packages/greet`, `packages/mathx`, and
  `examples/package-demo`. Arguments after the program file are
  available inside the program as the `arguments` list of text:
  `upi main.upi one two` makes `item 2 of arguments` be `"two"`.
- Files: `write "text" to file "note.txt"` (replaces the file),
  `append "more" to file "note.txt"`, `read file "note.txt"` (whole file
  as text), `read lines from file "note.txt"` (a list of lines), and
  `file "note.txt" exists`. Paths are relative to where you run `upi`.

## Limits

Exceeding a limit is a clear error, never silent corruption: 8192 lines,
2048 characters per line, 512 tokens per line, 4096 AST nodes and 128
levels of nesting per expression, 4096 variables, 256 functions,
8 parameters, 63-character names, 262144-character strings, 8192 items
per list, 1024 fields per record, 64 levels of JSON nesting, dates/times
in years 0001 to 9999 at whole-second precision, 512 nested
function calls, HTTP response bodies up to 262144 characters (the string
limit), 5 redirects, and a 10-second HTTP timeout. Integer arithmetic is exact up to
9007199254740991 (2^53 - 1); an integer literal or result beyond that is a
clear `number too large to represent exactly` error instead of a silently
rounded value. `read file` reads at most 262144 characters; use
`read lines from file` for bigger files. `while` has no hidden iteration
cap; it runs until its condition is false.

## Examples

Runnable programs in `examples/`:

- `hello.upi` — variables, a function, `when`, `repeat`.
- `fib.upi` — the Fibonacci sequence.
- `guess.upi` — a guessing game using `ask` and `while`.
- `balance.upi` — simple money arithmetic with a budget check.
- `lists.upi` — lists, `for each`, totals, `contains`.
- `text.upi` — trimming, case, `split`, and `join`.
- `files.upi` — writing, appending, and reading a file.
- `json.upi` — parsing JSON, reading and changing fields, writing JSON back.
- `date.upi` — a start date, a deadline 7 days later, and a meeting time.
- `http.upi` — GET and POST JSON against the local test server
  (`python3 tests/http_server.py --port 8765` first).
- `https.upi` — GET over verified HTTPS (needs a TLS build and
  network access to the site in the program).
- `website.upi` — a small website (`/`, `/about`, `/api`, `POST
  /echo`) served by Upi itself on `http://127.0.0.1:8080/`.
- `stdlib-test.upi`, `stdlib-cli.upi`, `stdlib-http.upi` — the
  standard library test helpers, flag parsing, and website router.
- `expense-tracker.upi` — a small real program: it summarises a week
  of expenses, finds the biggest one, checks the budget, and writes a
  report to `expense-report.txt`.

```sh
./native/upi examples/expense-tracker.upi
```

## Tests

`tests/` holds `.upi` programs with their expected `.out` output (and
`.err` for programs that must fail): operator precedence including `>`
and `<`, blank lines in blocks, nested blocks, `when`/`let`/`show`
inside functions, recursion, `while` past 100000 iterations, big numbers,
text comparison, negative numbers, lists, text tools, files, JSON and
records, dates/times, HTTP/HTTPS errors, and bounds errors. The runner
also starts local servers on `127.0.0.1` (`tests/http_server.py`, needs
`python3`) and checks HTTP GET, POST text, POST JSON, custom headers,
redirects, chunked bodies, and a 404 as a normal result, in both VM and
`--tree` mode. In a TLS build it also generates a throwaway local CA
and certificates (needs `openssl`, deleted after the run) and checks
verified HTTPS, an untrusted certificate, a wrong-host certificate, a
refused https-to-http downgrade redirect, and TLS spoken to a plain
HTTP server; in a build without TLS it checks that `https://` fails
clearly instead. No external network is touched. Run them with
`./tests/run_tests.sh` (94 tests in a TLS build, 87 without TLS),
plus `make test-embed` for the embedding API.

## Roadmap

The plan from v0.5 to v1.0 is in [ROADMAP.md](ROADMAP.md). Short
history of what already shipped:

- v0.1 Python prototype, syntax proof
- v0.2 Native C interpreter, standalone binary
- v0.3 Correct blocks, functions, expression parser, bounds checks, tests
- v0.4 Lists, text tools, file read/write, records and JSON, dates/times, HTTP/HTTPS get/post
- v0.5 Package manager + standard library (local packages, `use`, `stdlib/`), documentation and beginner examples, variadic functions
- v0.5 Self-hosting: the Upi compiler written in Upi, fixpoint-checked, with a bootstrap seed (`make bootstrap`) — Upi builds Upi with only a C compiler

- v0.6 Real-world app readiness: TLS prebuilt binaries, formal spec,
  consistent `try` / `otherwise`, HTTP/JSON polish, and regex
- v0.7 Gradual typing and developer tooling: optional type
  annotations, a lightweight LSP, and stack traces with column on
  every frame
- v0.8 Production scale: growing allocations, concurrent websites
  and HTTP, and `upi build`
- v0.9 Ecosystem and VM reliability: Git-URL packages with a hash
  lockfile, ASan/UBSan, and parser/VM fuzzing
- v1.0 Stability: frozen core syntax, showcase apps, and
  getting-started docs

## License

MIT, see [LICENSE](LICENSE).
