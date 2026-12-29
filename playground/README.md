# Upi Playground (experimental)

Try Upi in the browser: an editor, a Run button, and output.
Open `index.html` in any browser (it works from `file://`, no server and
no build step), pick an example (hello, balance, fib, lists, text, json, date, guess),
edit the code, and press Run (or Ctrl+Enter). Values for `ask` go in the
Input box, one per line. `index.html` is a single self-contained file:
the interpreter is inlined into it, so it also works in file previews
that serve only the HTML. After editing `upi.js`, re-inline it with
`node build.js` (the tests fail if the two drift apart).

## How it works

Two engines, one language. When `upi.wasm` is served next to
`index.html` (the GitHub Pages deploy builds it), the page runs the
native C interpreter compiled to WebAssembly (`upi-wasm.js` is the
small WASI shim: stdin for `ask`, in-memory files, no sockets), so
results are the CLI's results by construction. In a single-file
preview with no `upi.wasm`, it falls back to `upi.js`, a JavaScript
implementation of the Upi sentence syntax:
tokenizer, recursive-descent expression parser, indentation blocks,
functions with `give` and non-leaking locals, `when`/`otherwise`,
`while`, `repeat`, `for each`, lists, records and JSON
(`parse json`, `json of`, `field "name" of user`), dates/times in UTC
(`date "2026-12-28"`, `start + 7 days`, `weekday of start`, `now`,
`today`), text operations, regex (`matches`, `find`, `extract`,
`replace matching`), `try:` / `otherwise`, and `ask`.
The native C interpreter in `../native/upi.c` remains the reference.

Differences from native, on purpose:

- Files are virtual (in-memory per run), not real disk files.
- HTTP/HTTPS and websites are native only: `http get` / `http post`
  (http and https URLs alike) and `serve website` are clear errors
  here.
  The browser interpreter is synchronous with no sockets, and `fetch`
  from `file://` would be blocked by CORS anyway. Run HTTP programs
  with the native binary.
- The JS fallback has a step safety cap so the tab cannot hang;
  the WASM engine, like native `while`, has no cap.
- The WASM build needs WebAssembly exception handling (setjmp);
  browsers without it use the JS fallback automatically.
- It is a subset: anything outside the syntax above is a clear error
  with a line number, never a silent wrong result.
- It is a tree-walking interpreter, not a bytecode VM: native Upi
  compiles its AST to bytecode and runs heavy loops about 2.1-2.5x
  faster than its own tree executor (see `../benchmarks/README.md`).
  The playground does not get that speedup; results are identical.

## Tests

```sh
node test.js
WASI_SDK=/path/to/wasi-sdk sh build-wasm.sh   # builds upi.wasm
node test-wasm.js                             # native tests via WASM
```

`test.js` runs all native test cases in `../tests/` plus the examples
through the JS interpreter and compares output exactly.
`test-wasm.js` does the same through `upi.wasm` and skips cleanly
when it has not been built. `upi.wasm` is a build artifact and is
not committed.
