# Upi roadmap

Upi is a readable scripting and lightweight web/CLI language with a
single-binary C runtime and an embeddable C/JS engine. It is meant
for small programs that should stay easy to read: scripts, local
tools, JSON/HTTP glue, and tiny websites. It is not trying to
replace Rust or Go, and it is not splitting into two dialects.

This file recorded the plan from v0.5 to v1.0. **v1.0 is
implemented on the current tree.** Core syntax is frozen; see the
compatibility contract in [docs/SPEC.md](docs/SPEC.md).

## Where v1.0 already is

The current tree is **v1.0**. See [CHANGELOG.md](CHANGELOG.md).
It includes everything from v0.6 through v0.9, plus the v1.0
stability work:

- A native C interpreter, `--tree` executor, self-hosted compiler,
  `upi check` / `upi fmt` / `upi build`, and a regression suite.
- Standard library modules: `http`, `test`, `cli`, and `mathx`.
- Optional types, a lightweight LSP, and full stack traces.
- Growing runtime allocations, concurrent `serve website`,
  concurrent HTTP and timers, and `upi build`.
- Git-URL packages with `upi-lock.json` (commit SHA + content
  SHA-256), plus local directory and registry installs.
- ASan/UBSan in CI and bounded parser/VM/JSON/regex fuzzing.
- Showcase apps and [docs/GETTING-STARTED.md](docs/GETTING-STARTED.md).

HTTPS works in a source build (`make` with OpenSSL) and in
prebuilt release binaries, which link OpenSSL statically.

## Niche

Keep one language, one syntax, and one set of semantics across the
native VM, `--tree`, the self-hosted compiler, and the playground
wherever a feature exists. Prefer sentence-like forms
(`let name be "lopan"`, `show "Hello" then name`) and one obvious
way to write a call.

## v0.6 — Real-world app readiness

Implemented: TLS release binaries, formal spec, consistent
`try` / `otherwise`, HTTP/JSON polish, and regex.

## v0.7 — Gradual typing and developer tooling

Implemented: optional type annotations, a lightweight LSP, and
stack traces with column on every frame.

## v0.8 — Production scale

Implemented: dynamic runtime allocations, concurrent
`serve website`, concurrent I/O, and `upi build`.

## v0.9 — Ecosystem and VM reliability

Implemented:

- **Git-URL package dependencies** with a hash lockfile.
  `upi install` clones `https://`, `http://`, and `file://` URLs
  (optional `#ref`), records the commit and content SHA-256 in
  `upi-lock.json`, and verifies integrity on reinstall. Local
  directory and registry installs still work.
- **CI memory-safety checks** on `native/upi.c`: ASan/UBSan plus
  parser/tokenizer/VM/JSON/regex fuzzing.

## v1.0 — Stability

Implemented:

- **Frozen core syntax** with the backward-compatibility guarantee
  in [docs/SPEC.md](docs/SPEC.md). After v1.0, a program that ran
  on v1.0 keeps running.
- **Real-world showcase apps** in [`examples/showcase/`](examples/showcase/)
  using the release binary path, HTTPS/JSON, packages, the standard
  library, optional types, concurrent `serve website`, and
  `upi build`.
- **Interactive onboarding docs** in
  [docs/GETTING-STARTED.md](docs/GETTING-STARTED.md), linked from
  the README, plus start examples in the playground.

## Versioning

`VERSION` is the current tree version. Tagging `v*` publishes
prebuilt binaries from [`.github/workflows/release.yml`](.github/workflows/release.yml).
A 1.x release may add features; it does not change the meaning of
a conforming 1.0 program.
