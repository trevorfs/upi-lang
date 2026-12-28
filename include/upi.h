/* Upi embedding API.
 *
 * Run Upi programs inside your own C or C++ program:
 *
 *   #include <upi.h>
 *   int status = upi_run_source("show \"Hello\" then \"world\"\n", 0, NULL);
 *
 * Link with libupi (see docs/EMBEDDING.md):
 *   cc app.c -o app $(pkg-config --cflags --libs upi)
 * or drop native/upi.c into your build with -DUPI_NO_MAIN.
 *
 * Contract:
 * - One run at a time. The interpreter keeps state in globals, so
 *   these functions are not thread-safe and not re-entrant. State is
 *   reset before every run, so sequential runs in one process are
 *   fine and never see each other's variables or functions.
 * - `show` writes to stdout, errors write to stderr (same messages
 *   and line numbers as the standalone `upi` binary).
 * - The return value is the program's exit status: 0 on success,
 *   the N from `exit with N`, or 1 on any error. An error or `exit`
 *   inside the Upi program never terminates your process.
 * - argc/argv become the program's `arguments` list (argv[0] is
 *   `item 1 of arguments`). Pass 0/NULL for no arguments.
 * - Upi is experimental (see VERSION); this API may change between
 *   versions. Check upi_version() if you depend on a behavior.
 */
#ifndef UPI_H
#define UPI_H

#ifdef __cplusplus
extern "C" {
#endif

/* Version string of the linked interpreter, e.g. "0.5". */
const char *upi_version(void);

/* Run Upi source text. `use "..."` packages resolve relative to the
 * current directory, as with a program file there. */
int upi_run_source(const char *source, int argc, char **argv);

/* Run a .upi file; `use "..."` resolves relative to that file. */
int upi_run_file(const char *path, int argc, char **argv);

/* Parse and compile source without running it (no side effects).
 * Returns 0 when well-formed, 1 on error. This is `upi check`. */
int upi_check_source(const char *source);

#ifdef __cplusplus
}
#endif

#endif /* UPI_H */
