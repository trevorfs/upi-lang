# Upi roadmap

Upi is a readable scripting and lightweight web/CLI language with a
single-binary C runtime and an embeddable C/JS engine. It is meant
for small programs that should stay easy to read: scripts, local
tools, JSON/HTTP glue, and tiny websites. It is not trying to
replace Rust or Go, and it is not splitting into two dialects.

This file is the plan from the current tree to v1.0. Syntax and
behavior can still change before v1.0; each milestone lists what
must be true before that version is tagged.

## Where v0.5 already is

The current release is **v0.5 (experimental)**. `main` also carries
unreleased language and packaging work on top of that tag (see
[CHANGELOG.md](CHANGELOG.md)). Together they already include:

- A native C interpreter in [`native/upi.c`](native/upi.c): tokenizer,
  recursive-descent parser, AST, bytecode compiler, and stack VM.
  `--tree` still runs the older tree-walking executor; both must
  print the same results.
- A self-hosted compiler in [`selfhost/compiler.upi`](selfhost/compiler.upi)
  that compiles Upi to C, with a shipped bootstrap seed
  (`make bootstrap`) and a fixpoint check.
- Tooling: `upi check` (parse and compile, never run), `upi fmt`,
  and a regression suite in `tests/`.
- Standard library modules: `http`, `test`, `cli`, and `mathx`
  ([docs/STDLIB.md](docs/STDLIB.md)).
- A C embedding API (`libupi`, [`include/upi.h`](include/upi.h)),
  a JavaScript engine used by the playground, and a VS Code
  extension in [`tools/vscode-upi/`](tools/vscode-upi/).
- Language features that real scripts already use: indentation
  blocks, functions (including variadic `many`), lists, records and
  JSON, dates/times in UTC, files, `http get`/`http post`,
  `serve website`, local packages (`use`, `upi install`),
  `try:` / `otherwise`, `break` / `continue`, and lexical scoping.

HTTPS already works in a source build (`make` with OpenSSL). Until
this kickoff, prebuilt release binaries were built with `TLS=0`, so
`https://` failed unless the user compiled from source.

Honest limits that the later milestones address: no formal spec
until this kickoff, no regex, no optional types, no LSP, no Git
package URLs, no async I/O, and websites are a small sequential
HTTP server.

## Niche

Keep one language, one syntax, and one set of semantics across the
native VM, `--tree`, the self-hosted compiler, and the playground
wherever a feature exists. Prefer sentence-like forms
(`let name be "lopan"`, `show "Hello" then name`) and one obvious
way to write a call. Grow the standard library and the runtime so
a small app does not need a Python shim for HTTP, JSON, or text.

## v0.6 — Real-world app readiness

Goal: a person can install a prebuilt binary and write a small
HTTP/JSON/CLI program without compiling Upi or dropping into
another language for the missing pieces.

- **TLS in prebuilt release binaries.** Linux and macOS tarballs
  (x86_64 and arm64) are built with `-DUPI_WITH_TLS` and link
  OpenSSL so `https://` works out of the box. Certificate
  verification stays mandatory. `make TLS=0` remains the http-only
  source build.
- **Formal spec.** [`docs/SPEC.md`](docs/SPEC.md) describes the
  language as implemented in `native/upi.c` and
  `selfhost/compiler.upi`. Language changes update the spec in the
  same change.
- **Structured error handling.** v0.5 already has `try:` with an
  `otherwise` handler that binds the error message. v0.6 keeps that
  form (no second `try`/`catch` dialect) and makes it consistent
  across native, self-host, and playground, including any remaining
  handler-name restrictions.
- **HTTP / JSON / regex stdlib polish.** Tighten the existing HTTP
  client and JSON builtins, and add a small regex module, so common
  app tasks do not need an external script. Non-2xx stays a normal
  HTTP result; invalid JSON stays a clear error.

## v0.7 — Gradual typing and developer tooling

Goal: larger programs get optional checks and editor help without
changing the untyped language.

- **Optional type annotations**, one syntax, validated by
  `upi check`. Unannotated programs keep today's dynamic behavior.
- **A lightweight LSP** wired into [`tools/vscode-upi/`](tools/vscode-upi/)
  for diagnostics, hover, and go-to-definition on `.upi` files.
- **Full runtime stack traces**: file, line, column, and call stack
  on uncaught errors. Current errors already print file, line,
  column, and a call stack with file and line; v0.7 fills the
  remaining gaps (column on every frame, same shape on every
  backend that reports errors).

## v0.8 — Ecosystem and VM reliability

Goal: share code and trust the C runtime under hostile input.

- **Git-URL package dependencies** with a hash lockfile. Today's
  `upi install` copies a local directory or a name from a local
  registry; nothing is downloaded.
- **CI memory-safety checks** on `native/upi.c`: ASan/UBSan (CI
  already builds those) plus parser/VM fuzzing.
- **Simple async I/O** for network and timers, so a program can
  wait on more than one request or a timeout without inventing
  threads in Upi. The current HTTP client and website server are
  synchronous.

## v1.0 — Stability

Goal: a version people can rely on.

- **Frozen core syntax** with backward-compatibility guarantees.
  After v1.0, a program that ran on v1.0 keeps running.
- **Real-world showcase apps** that use the release binary, HTTPS,
  packages, and the standard library.
- **Interactive onboarding docs** that take a new user from install
  to a working script and a small website.

## Versioning

`VERSION` is the current tree version. Tagging `v*` publishes
prebuilt binaries from [`.github/workflows/release.yml`](.github/workflows/release.yml).
Until v1.0, a milestone is done when its bullets are implemented,
documented, and covered by tests — not when the calendar says so.
