# Changelog

All notable changes to Upi are recorded here.

## v1.1.2 — 2027-01-02

- `VERSION` is 1.1.2. `upi --version` prints `Upi 1.1.2`.

- GPU compute for AI/data work: `gpu available`, `gpu info`,
  `gpu add`, `gpu multiply`, `gpu dot`, `gpu sum`, `gpu relu`,
  and `gpu matmul` phrases, plus a `gpu` standard library module.
  CUDA is loaded at runtime with embedded PTX kernels, so no CUDA
  toolkit is needed to build or run; without a GPU the same
  phrases compute on the CPU. See docs/GPU.md.

## v1.1.1 — 2026-12-31

- `VERSION` is 1.1.1. `upi --version` prints `Upi 1.1.1`.
- Correct the version label that still said 1.0.1 after the v1.1.0 tag.

## v1.0.1 — 2026-12-29

- `VERSION` is 1.0.1. `upi --version` prints `Upi 1.0.1`.
- `upi build` works from a downloaded release tarball and from any
  working directory. The compiled runtime is embedded in the `upi`
  binary, resolved relative to the executable when present, and
  packaged as `native/upi_rt.c` in release tarballs.
- Typed `upi build` functions (`as number` / `giving number`,
  including mixed calls, recursion, loops, and list indexing) emit
  valid C. Number arithmetic is unboxed, and `list of number`
  get/set is a fast path so compiled DP/array programs beat the VM.
- New builtin `byte i of text` returns the byte/character code at a
  1-based index.

## v1.0 — 2026-12-29

- `VERSION` is 1.0. `upi --version` prints `Upi 1.0 (https)` or
  `Upi 1.0 (http only, built without TLS)`. The experimental label
  is gone.
- Core syntax is frozen. The compatibility contract is in
  `docs/SPEC.md`. `tests/59-v1-frozen.upi` and `tests/v1_compat.sh`
  check the native VM, `--tree`, `upi build`, the self-hosted
  compiler, and the playground.
- Showcase apps in `examples/showcase/`: a notes CLI, a status
  website, and a package consumer, with `tests/showcase.sh`.
- Getting-started docs in `docs/GETTING-STARTED.md`, linked from
  the README, plus playground start examples.
- Playground "Getting started" and related links now point at GitHub,
  so they work on the GitHub Pages site
  (`https://trevorfs.github.io/upi-lang/`).

## v0.9 — 2026-12-29

- Git-URL packages: `upi install https://...`, `http://...`, or
  `file://...` with optional `#ref`. The lockfile `upi-lock.json`
  records the resolved commit and a content SHA-256. Reinstall
  verifies those hashes and fails on tamper. Local directory and
  registry installs still work.
- CI runs the ASan/UBSan test suite and a bounded
  parser/tokenizer/VM/JSON/regex fuzz pass
  (`native/fuzz_upi.c`, `tests/fuzz.sh`).

## v0.8 — 2026-12-29

- Lists, records, strings, variables, functions, and source lines
  grow with the program. The old fixed ceilings are gone; allocation
  failure is `out of memory`.
- `serve website` accepts connections concurrently. Request I/O runs
  on worker threads; the Upi handler still runs under a VM lock so
  program semantics stay sequential.
- Concurrent I/O phrases: `wait 1 second`, `http get all urls`,
  `start http get url`, and `finish task`.
- `upi build <file.upi> [-o output]` compiles a program to a native
  binary through C. Typed `number` functions use unboxed `double`
  code. The compiled runtime reference-counts values and frees
  remaining objects at shutdown.

## v0.7 — 2026-12-29

- Optional type annotations: `let name as text be "lopan"`,
  `to add a as number and b as number giving number:`. Types cover
  `number`, `text`, `nothing`, `date`, lists, and records.
  Unannotated programs keep the v0.6 dynamic behavior. `upi check`
  reports unknown types and mismatches with file, line, and column.
  Native VM, `--tree`, the self-hosted compiler, and the playground
  accept the same syntax.
- Lightweight Language Server Protocol server wired into
  `tools/vscode-upi/` for diagnostics, hover, and go-to-definition.
- Uncaught runtime errors print file, line, column, and a call
  stack with file, line, and column on every frame. Native VM,
  `--tree`, self-hosted C output, and the playground share that
  shape.
- `VERSION` is 0.7.

## v0.6 — 2026-12-29

- `try:` / `otherwise` is consistent across the native VM, `--tree`,
  the self-hosted compiler, and the playground. Any non-reserved
  handler name works (`otherwise problem:`); plain `otherwise:`
  binds nothing. Nested handlers, function-local handler names, and
  catchable JSON/regex errors are covered by tests.
- HTTP client polish: query strings with or without a path are
  sent, a caller `Accept` or `User-Agent` replaces the default, and
  non-2xx stays a normal result. The self-hosted HTTP client now
  keeps query strings and turns POST into GET on 301/302/303, matching
  the interpreter.
- JSON polish: invalid JSON stays a clear, catchable error with a
  character position. The self-hosted parser now uses the same
  strict number, escape, surrogate, and control-character rules as
  the interpreter. Nested arrays/records, unicode, nulls, and
  escaping round-trip through `parse json` / `json of`.
- Regex builtins: `text matches pattern`, `find pattern in text`,
  `find all pattern in text`, `extract pattern from text`, and
  `replace matching pattern with replacement in text`. Invalid
  patterns are clear errors. The same dialect runs on every backend.
- Self-hosted `give` inside `try:` now evaluates the return value
  before popping the handler, so a runtime error in that expression
  is caught.
- Playground `build.js` inlines the interpreter with a function
  replacement so `$` sequences in the engine are not treated as
  `String.replace` patterns.
- `VERSION` is 0.6.

## Unreleased

- Playground WebAssembly build compiles again with wasi-sdk-25.
  POSIX-only headers and features (`sys/wait.h`, `fork`/`waitpid`/
  `exec`, `mkdtemp`, Git package clone, `upi build`) are guarded
  for WASI and report a clear native-only error. CI builds
  `playground/upi.wasm` on every pull request.
- v0.6 kickoff docs: [ROADMAP.md](ROADMAP.md) (v0.5 → v1.0) and
  [docs/SPEC.md](docs/SPEC.md) (formal language spec derived from
  `native/upi.c`, `selfhost/compiler.upi`, and the test suite).
- Prebuilt release binaries are built with TLS (`-DUPI_WITH_TLS`).
  OpenSSL is linked statically on Linux and macOS so the tarball
  runs without a matching `libssl`. HTTPS still verifies
  certificates; well-known system CA bundle paths are loaded when
  OpenSSL's compiled-in default directory is missing. `make TLS=0`
  remains the http-only source build. Release asset names use
  `linux-arm64` (matching `install-release.sh`), not `linux-aarch64`.
- Playground `index.html` is regenerated so the inlined interpreter
  matches `upi.js` again (`make test` / CI).
- Call syntax is unambiguous: 0-argument calls stay `tick` / `tick()`,
  1-argument calls stay `greet "lopan"` / `greet("lopan")`, and two or
  more arguments always need parentheses (`add(2, 3)`). The old form
  `add 2 and 3` is a clear error with line and column, never a silent
  guess. **Breaking:** rewrite multi-argument sentence calls to
  parentheses.
- `not` now binds looser than comparisons, so `not 1 == 0` means
  `not (1 == 0)`. `upi check` warns when `and` and `or` are mixed
  without parentheses. **Breaking:** parenthesize old `not x == y`
  if you meant `(not x) == y`.
- Connector words (`be`, `then`, `times`, `each`, `in`, `with`,
  `from`, `by`, `many`) and `and` / `or` / `not` are contextual names
  when they are not filling their keyword role. Core statement words
  and `true` / `false` stay reserved.
- Errors include a column number (`error line 3 column 10 in file:
  ...`) as well as the line.
- Language basics: `otherwise when` else-if chains, `break` and
  `continue` in loops, `try:` / `otherwise error:` error handling,
  short-circuit `and`/`or` with conventional precedence (`and`
  binds tighter than `or`), lexical scoping (a function reads
  module/top-level variables and globals, never a caller's locals;
  writes stay local unless `global`), contextual keywords (builtin
  words like `length`, `date`, `item`, `text` can be names when the
  builtin phrase is not being used), and conversions:
  `number of "42"`, `text of value`, and
  `substring of text from A to B` (1-based, inclusive).
- Errors name the file and line and print a call stack. A runtime
  error inside a website handler is now a 500 response and the
  server keeps serving, instead of stopping. `upi fmt` rejects
  binary/oversized input instead of hanging on it.
- Lists and records are copy-on-write (assignment shares, first
  mutation copies) and records use a hash index, so passing big
  values around no longer deep-copies them every time. Observable
  value semantics are unchanged.
- Packaging: release tarball names are canonical everywhere
  (`upi-<version>-<os>-<arch>.tar.gz`), script/binary executable
  bits are set explicitly in tarballs and restored in CI, and
  checksums are verified in the release workflow.

- String and HTTP body limits raised from 1024 to 262144 characters:
  runtime text is heap-owned, so a program can build a whole web
  page by concatenation, `read file` a large file, parse a GitHub
  search reply from `http get`, and serve or receive large website
  bodies. Source literals stay bounded by the 2048-character line;
  names, field names, URLs (8192), and header values (8192) keep
  small caps. Native, playground, and self-hosted programs share
  the new limit.
- Bounty Scout example is now a combo: Upi serves the page and a
  JSON API, and inline JavaScript in the page renders it live
  (search, reward/language filters, sorting, auto-refresh), the
  same shape as a React frontend with Upi as the backend.

- GitHub Actions CI (Linux gcc/clang x TLS on/off, ASan+UBSan,
  macOS, playground tests), a Pages workflow that builds the
  playground WebAssembly engine and deploys it, and a release
  workflow: pushing a `v*` tag builds prebuilt tarballs for Linux
  and macOS (x86_64 and arm64) with SHA-256 files. Release binaries
  were first shipped without TLS; current release builds enable TLS
  (see Unreleased). `install-release.sh` installs one with checksum
  verification, and `packaging/homebrew/upi.rb` is a formula
  template for a future tap.
- Playground WebAssembly engine: the native C interpreter compiled
  to wasm32-wasi (`playground/build-wasm.sh`, needs a WASI SDK), so
  the deployed playground runs the same VM as the CLI. `index.html`
  prefers `upi.wasm` when served next to it and falls back to the
  inlined JS interpreter in a single-file preview. http/serve stay
  clear native-only errors; files are in-memory per run.
- Standard library: `stdlib/test.upi` (assert helpers, summary,
  exit status), `stdlib/cli.upi` (flag parsing over `arguments`),
  and `stdlib/http.upi` (response helpers and a small router for
  `serve website`), with examples and `docs/STDLIB.md`.
- `upi check <file.upi>...` parses and compiles without running a
  statement (no side effects), with style warnings; `upi fmt
  [--write|--check]` is a safe idempotent formatter. The embedding
  API gains `upi_check_source()`.

- Install/embed/upgrade packaging: `./install.sh` (no sudo, installs
  binary, `libupi.a`/`.so`, `include/upi.h`, pkg-config file, stdlib,
  docs, examples), `make lib` / `install` / `uninstall` / `dist`,
  and a `CMakeLists.txt` (`upi::upi` for `add_subdirectory`).
- Embedding API (`include/upi.h`): `upi_version()`,
  `upi_run_source()`, `upi_run_file()` run programs inside a host
  process; errors and `exit with N` return a status code instead of
  terminating the host, and state resets between runs. One run at a
  time (not thread-safe). Example host in `examples/embed/host.c`,
  test in `tests/embed_test.c` (`make test-embed`).
- JavaScript package metadata (`package.json`, `index.d.ts`) so the
  playground engine can be `require()`d with types.
- Installed `upi` finds its standard library relative to the binary
  on Linux (`<prefix>/share/upi/stdlib`); `UPI_HOME` still works
  everywhere. New docs: `docs/INSTALL.md`, `docs/EMBEDDING.md`,
  `docs/UPGRADING.md`.

- Websites (native only): `serve website on port 8080 with handle`
  runs a small HTTP server whose handler is an ordinary Upi function.
  It receives a request record (`method`, `path`, `query`, `body`,
  `headers`) and gives back HTML text or a `status`/`body`/`type`/
  `headers` record. Default bind is `127.0.0.1`; `at "0.0.0.0"`
  listens on every interface. Example in `examples/website.upi`,
  checked locally in VM and `--tree` mode. Limits: sequential
  requests, 1024-character text bodies, no HTTPS server, auth, static
  files, or concurrency yet; playground and self-hosting compiler
  reject it clearly for now.

## v0.5 — 2026-12-28

- Packages and modules (native only): top-level `use "greet"` loads an
  installed package from `upi_modules/`, a sibling `.upi` file, or
  `stdlib/`; each file loads once. `upi init`, `upi install` (local
  directory or by name from a local `$UPI_REGISTRY` directory; no
  central registry yet, nothing is downloaded), `upi packages`, and
  `upi remove` manage `./upi_modules/` and `./upi.json`. Sample
  packages live in `packages/greet` and `packages/mathx`, with a demo
  in `examples/package-demo`. Program arguments after the file name
  are the `arguments` list inside the program.
- Documentation: `docs/GETTING-STARTED.md` tutorial,
  `docs/LANGUAGE.md` reference, `docs/PACKAGES.md` package guide, and
  ten numbered beginner examples in `examples/beginner/` whose exact
  output is checked by the test runner in VM and `--tree` mode.
- Variadic functions: a last `many numbers` parameter collects extra
  arguments into a list (`to total many numbers:`, `total 1 and 2`,
  `total` alone, `total(10, 20)`), with fixed parameters first
  (`to greet name and many words:`). Native VM, `--tree`, and
  playground all support it.
- `global name be value` (writes inside functions persist), `exit`
  and `exit with N`, boolean `and`/`or` (both sides evaluated), and
  bare function calls as statements, in native VM, `--tree`, and
  playground.
- Self-hosting stages 1-6 in `selfhost/`: the Upi compiler is
  written in Upi (`selfhost/compiler.upi`) and compiles the full
  language — lists/`for each`, records/JSON, dates, files,
  HTTP/HTTPS, packages, variadic functions — to C, differentially
  tested against the native interpreter on every run. It compiles
  itself to byte-identical C (fixpoint), and the shipped generated
  seed `selfhost/bootstrap.c` builds the compiler with only a C
  compiler (`make bootstrap`), so Upi no longer needs an interpreter
  to exist. Details and limits in `selfhost/README.md`.
- List limit raised from 1024 to 8192 items and the AST node limit
  from 4096 to 16384 (native and playground), so real programs the
  size of the compiler itself fit comfortably.

## v0.4 — 2026-12-28

First public-ready release. The native interpreter is a standalone C
binary; it does not need Python at runtime.

### Language

- Sentence-like syntax: `let name be "lopan"`, `show "Hello" then name`,
  `to add a and b:` with `give a + b`, called as `show add 2 and 3`.
- Blocks by indentation; blank lines and `#` comments never end a block.
- `when` / `otherwise`, `repeat N times`, `while`, `ask` for input.
- Functions with up to 8 parameters, recursion, and local variables that
  never leak into the caller. `give` returns immediately.
- Lists: `list of 10 and 20`, `add 40 to scores`, `item 2 of scores`,
  `length of scores`, `for each score in scores:`, `contains`, joining
  with `+`. Lists are copied on assignment.
- Text tools: `uppercase of`, `lowercase of`, `trim`, `contains`,
  `starts with`, `ends with`, `replace ... with ... in ...`,
  `split ... by ...`, `join ... with ...`.
- Files: `write ... to file ...`, `append ... to file ...`,
  `read file ...`, `read lines from file ...`, `file ... exists`.
- Dates and times in UTC (identical results on every machine):
  `date "2026-12-28"`, `moment "2026-12-28 20:55:18"`, `now`, `today`,
  durations like `7 days` / `2 hours` as seconds, `start + 7 days`,
  `days between start and deadline`, `weekday of start`,
  `month name of start`, `year`/`month`/`day`/`hour`/`minute`/`second
  of ...`, `date of meeting` and `time of meeting` as text,
  `timestamp of start`, and `moment at timestamp 0`. Invalid calendar
  dates such as `2026-02-30` and adding two dates are clear errors.
- HTTP/HTTPS (native only): `http get "https://example.com/hello"`,
  `http post "http://..." with "hello"`, and
  `http post json "http://..." with user` return a record with
  `status`, `ok`, `body`, and `headers` (lowercased field names).
  Custom headers via `with headers (record with ...)`. Redirects are
  followed up to 5 times, `Authorization` is never forwarded to a
  different host, chunked bodies are decoded, and a non-2xx status is
  a normal result, not an error. HTTPS uses OpenSSL (TLS 1.2 or
  newer) in the default `make` build and always verifies the server
  certificate against the system CA store (or `UPI_CA_FILE` for a
  private CA) plus the host name; there is no insecure mode, a
  redirect from https down to http is refused, and a `make TLS=0`
  build without OpenSSL rejects `https://` URLs with a clear error
  instead of downgrading them.
- Records and JSON: `parse json text` (objects become records, arrays
  become lists, `true`/`false` become `1`/`0`, `null` becomes
  `nothing`), `json of user` back to compact JSON text,
  `field "name" of user`, `record with name "lopan" and age 30`,
  `empty record`, `set field ... of ... to ...`,
  `remove field ... from ...`, `fields of user`, `contains` for field
  names, and `for each key in user:`. Invalid JSON fails with a clear
  error and character position, never a silent wrong value.

### Correctness

- The interpreter is now a tokenizer, a recursive-descent parser that
  builds a statement and expression AST, and an executor. Parsing has no
  side effects; syntax errors are reported before anything runs.
- The AST is compiled to bytecode and run by a stack VM by default
  (variables in compile-time slots, function calls saving only the
  slots the callee may write instead of copying the whole environment).
  Heavy loops run about 2.1-2.5x faster than the tree-walking executor
  (median of 5, `gcc -O2`; see `benchmarks/README.md`). The tree
  executor remains available with `--tree`, and VM and tree output,
  errors, and exit codes are tested identical. The playground still
  uses a JavaScript tree-walking interpreter and does not get the
  speedup, only identical results.
- Operator precedence is correct, including comparisons:
  `show 2 + 1 > 10` prints `0`.
- Function bodies run fully (`when`, `let`, `show` included), nested
  blocks behave, and parameters do not leak.
- Every limit (lines, line length, tokens, AST size, variables,
  functions, parameters, name and string length, list size, call depth)
  fails with a clear, line-numbered error instead of overflowing.
- Integer arithmetic is exact up to 9007199254740991 (2^53 - 1); beyond
  that is a clear `number too large to represent exactly` error.
- `while` has no hidden iteration cap.

### Examples and tests

- Examples: `hello`, `fib`, `guess`, `balance`, `lists`, `text`,
  `files`, `json`, `date`, `http` (against the local test server),
  `https` (verified HTTPS), and
  `expense-tracker`, a small real program that summarises a
  week of expenses and writes a report file.
- 44 regression tests in a TLS build (38 without TLS) run by
  `./tests/run_tests.sh`: `.upi` programs in `tests/` with expected
  `.out` (and `.err` for programs that must fail), generated bounds
  tests, and HTTP/HTTPS tests against local servers on `127.0.0.1`
  (`tests/http_server.py`, throwaway local CA and certificates) in
  both VM and `--tree` mode, including untrusted and wrong-host
  certificates and a refused https-to-http downgrade redirect. No
  external network is touched.

### Known limits

- Experimental: do not rely on Upi for production work yet.
- `read file` reads at most 1024 characters; use
  `read lines from file` for bigger files.
- HTTPS needs a TLS build with OpenSSL (`make`); a `make TLS=0`
  build is http-only and rejects `https://` URLs clearly. Response
  bodies are limited to 1024 characters (the string limit), requests
  time out after 10 seconds, and the playground cannot make HTTP or
  HTTPS requests.
- No package manager or standard library yet; that is the v0.5 plan.
- Not self-hosting yet; the interpreter is written in C. Writing the
  Upi compiler in Upi is the v1.0 goal.

## v0.3 — 2026-12-28

- Correct blocks, functions, expression parser, bounds checks, and the
  first regression test suite.

## v0.2 — 2026-12-28

- Native C interpreter compiling to a standalone binary.

## v0.1 — 2026-12-28

- Python prototype proving the sentence-like syntax.
