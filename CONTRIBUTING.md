# Contributing to Upi

Thanks for trying Upi. It is experimental: syntax and behavior can still
change between versions. Bug reports, small fixes, examples, and ideas are
all welcome.

## Build and test

You need a C compiler (gcc or clang). The default build has HTTPS
support and needs the OpenSSL development files (`libssl-dev` on
Debian/Ubuntu, `openssl-devel` on Fedora, `brew install openssl` on
macOS with `make OPENSSL_PREFIX=$(brew --prefix openssl)`):

```sh
make
./native/upi examples/hello.upi
./tests/run_tests.sh
```

Without OpenSSL, `make TLS=0` builds an http-only binary (https://
URLs then fail with a clear error, never a downgrade). By hand, the
same builds are:

```sh
gcc -O2 -Wall -Wextra -DUPI_WITH_TLS -o native/upi native/upi.c -lssl -lcrypto -lm
gcc -O2 -Wall -Wextra -o native/upi native/upi.c -lm   # http-only
```

All tests must pass before and after your change (`make test`,
plus `make test-embed` when touching the interpreter or packaging). The test run prints one
`PASS`/`FAIL` line per case and ends with a summary such as
`75 passed, 0 failed` in a TLS build, `69 passed, 0 failed` without TLS.

## Reporting a bug

Please include:

- The smallest `.upi` program that shows the problem.
- What you expected it to print, and what it actually printed (or the
  exact error message).
- Your Upi version (`./native/upi --version`) and operating system.

A wrong result with no error message is the most serious kind of bug in a
language, so those reports are especially valuable.

## Adding a test

Every bug fix and every new feature needs a test in `tests/`:

1. Add `tests/NN-short-name.upi` with a small program. Use the next free
   number.
2. Add `tests/NN-short-name.out` with the exact expected stdout,
   including the trailing newline.
3. If the program must fail, also add `tests/NN-short-name.err`
   containing a distinctive part of the expected error message. The
   runner then checks that the program exits non-zero and that stderr
   contains that text.
4. Run `./tests/run_tests.sh` and paste the full output in your pull
   request.

## Changing the language

- Keep the sentence-like style: code should read close to plain English
  (`let name be "lopan"`, `show "Hello" then name`).
- Prefer one obvious way to say something over several aliases.
- Exceeding a limit must be a clear error with a line number, never a
  crash, silent truncation, or a quietly wrong result.
- Update `README.md` (syntax, limits, examples), `docs/SPEC.md`,
  and `CHANGELOG.md` in the same change.
- Add or update an example in `examples/` when a feature is meant for
  everyday programs.

## Code layout

- `native/upi.c` — the current interpreter: tokenizer, recursive-descent
  parser, AST, bytecode compiler, stack VM, plus the old tree executor
  behind `--tree`. One file on purpose, for now. VM and tree output must
  stay identical; check both when changing semantics.
- `examples/` — runnable `.upi` programs.
- `tests/` — regression tests with expected output, plus
  `http_server.py`, the local `127.0.0.1` HTTP/HTTPS server the tests
  and the `http` example talk to (no external network; the runner
  generates a throwaway local CA and certificates for the HTTPS
  tests and deletes them afterwards).
- `upi.py` — the original Python prototype, kept for reference only.
  New work goes in the native interpreter.
- `include/upi.h` — the public embedding API. Changing it needs a
  `CHANGELOG.md` entry and a `make test-embed` pass.
- `install.sh`, `Makefile` install/lib/dist targets, `CMakeLists.txt`,
  `package.json` — packaging. Test installs into a throwaway prefix
  (`PREFIX=/tmp/upi-test ./install.sh`), never your real one.

## License

By contributing, you agree that your contribution is licensed under the
MIT License in [LICENSE](LICENSE).
