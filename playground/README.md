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

Emscripten was not available, so instead of WebAssembly this uses
`upi.js`, a JavaScript implementation of the Upi 0.4 sentence syntax:
tokenizer, recursive-descent expression parser, indentation blocks,
functions with `give` and non-leaking locals, `when`/`otherwise`,
`while`, `repeat`, `for each`, lists, records and JSON
(`parse json`, `json of`, `field "name" of user`), dates/times in UTC
(`date "2026-12-28"`, `start + 7 days`, `weekday of start`, `now`,
`today`), text operations, and `ask`.
The native C interpreter in `../native/upi.c` remains the reference.

Differences from native, on purpose:

- Files are virtual (in-memory per run), not real disk files.
- HTTP/HTTPS and websites are native only: `http get` / `http post`
  (http and https URLs alike) and `serve website` are clear errors
  here.
  The browser interpreter is synchronous with no sockets, and `fetch`
  from `file://` would be blocked by CORS anyway. Run HTTP programs
  with the native binary.
- A step safety cap stops runaway programs so the tab cannot hang;
  native `while` has no cap.
- It is a subset: anything outside the syntax above is a clear error
  with a line number, never a silent wrong result.
- It is a tree-walking interpreter, not a bytecode VM: native Upi
  compiles its AST to bytecode and runs heavy loops about 2.1-2.5x
  faster than its own tree executor (see `../benchmarks/README.md`).
  The playground does not get that speedup; results are identical.

## Tests

```sh
node test.js
```

Runs all native test cases in `../tests/` plus the examples through
the JS interpreter and compares output exactly.
