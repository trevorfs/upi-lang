# Embedding Upi in your project

Upi can run inside your own program, so a project can offer
sentence-like scripting without shelling out to the `upi` binary.

## C / C++

```c
#include <upi.h>
#include <stdio.h>

int main(void) {
    printf("Upi %s\n", upi_version());
    int status = upi_run_source(
        "to greet name:\n"
        "    give \"Hello \" + name\n"
        "show greet \"world\"\n", 0, NULL);
    return status;   /* 0, the `exit with N` code, or 1 on error */
}
```

Build against an installed Upi:

```sh
cc app.c -o app $(pkg-config --cflags --libs upi)
```

Or vendor it: copy `native/upi.c` and `include/upi.h` into your tree
and compile `upi.c` with `-DUPI_NO_MAIN` (add `-DUPI_WITH_TLS` and
`-lssl -lcrypto` for HTTPS). CMake: `add_subdirectory(upi-lang)` then
`target_link_libraries(my_app PRIVATE upi::upi)`.
A runnable host is in `examples/embed/host.c`; the API test is
`tests/embed_test.c` (`make test-embed`).

### Contract

- **One run at a time.** Interpreter state lives in globals:
  `upi_run_source` / `upi_run_file` are not thread-safe and not
  re-entrant. State resets before every run, so sequential runs in
  one process are fine and never see each other's variables.
- **Errors never kill your process.** A runtime error returns 1 and
  prints the same `error line N: ...` message as the CLI to stderr;
  `exit with N` returns N. Your program keeps running either way.
- **`show` writes to stdout.** There is no output-capture callback
  yet; redirect stdout if you need the text.
- **Arguments:** `argc`/`argv` become the program's `arguments` list
  (`argv[0]` is `item 1 of arguments`).
- **`use "..."`** resolves like the CLI: `upi_modules/`, next to the
  program file (for `upi_run_file`), `./stdlib`, the installed
  standard library, then `$UPI_HOME/stdlib`.
- **Versioning:** Upi is experimental and this API may change
  between versions; check `upi_version()` and [UPGRADING.md](UPGRADING.md).

Not yet: calling host functions from Upi, passing values in/out
(other than arguments and exit status), and output capture. Those
are the natural next steps for the API; until then, exchange data
through files, JSON text, or program arguments.

## JavaScript / browser

```js
const Upi = require('upi-lang');   // or <script src="upi.js"> -> window.Upi
const result = Upi.run('show "Hello" then 2 + 3');
console.log(result.output);        // "Hello 5\n"
```

`Upi.run(source)` returns `{ output, files, exitCode? }` and throws
`Upi.UpiError` (with `.line`) on error. Each call is independent.
HTTP/HTTPS, websites, and packages are native-only and error
clearly in JS. TypeScript types ship in `index.d.ts`.
