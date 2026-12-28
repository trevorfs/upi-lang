/* Embedding API test: build via `make test-embed`. */
#include <stdio.h>
#include <string.h>
#include "upi.h"

static int failures = 0;
static void check(const char *name, int got, int want) {
    if (got == want) printf("PASS %s\n", name);
    else { printf("FAIL %s: got %d, want %d\n", name, got, want); failures++; }
}

int main(void) {
    printf("upi_version: %s\n", upi_version());
    check("version non-empty", upi_version()[0] != 0, 1);

    check("run source", upi_run_source(
        "let name be \"embed\"\nshow \"Hello\" then name\n", 0, NULL), 0);

    /* An error returns 1 and must not kill this host process. */
    check("error returns 1", upi_run_source("show missing_name\n", 0, NULL), 1);
    check("host alive after error", upi_run_source("show \"alive\"\n", 0, NULL), 0);

    /* exit with N returns N, host keeps running. */
    check("exit code", upi_run_source("show \"bye\"\nexit with 7\nshow \"never\"\n", 0, NULL), 7);
    check("host alive after exit", upi_run_source("show \"again\"\n", 0, NULL), 0);

    /* State resets between runs: x from run 1 is unknown in run 2. */
    check("set var", upi_run_source("let x be 41\nshow x + 1\n", 0, NULL), 0);
    check("state reset", upi_run_source("show x\n", 0, NULL), 1);

    /* Functions and lists work embedded; arguments pass through. */
    char *args[] = { "one", "two" };
    check("arguments", upi_run_source(
        "show length of arguments then item 2 of arguments\n", 2, args), 0);
    check("function+list", upi_run_source(
        "to total many numbers:\n"
        "    let sum be 0\n"
        "    for each n in numbers:\n"
        "        let sum be sum + n\n"
        "    give sum\n"
        "show total 10 and 20 and 12\n", 0, NULL), 0);

    /* check parses+compiles without running: no output, no exit. */
    check("check ok", upi_check_source("show \"not printed\"\nexit with 7\n"), 0);
    check("check syntax error", upi_check_source("when 5 > :\n    show 1\n"), 1);
    check("check null", upi_check_source(NULL), 1);

    check("missing file", upi_run_file("no-such-file.upi", 0, NULL), 1);
    check("null source", upi_run_source(NULL, 0, NULL), 1);

    printf(failures ? "embed: %d FAILED\n" : "embed: all passed\n", failures);
    return failures ? 1 : 0;
}
