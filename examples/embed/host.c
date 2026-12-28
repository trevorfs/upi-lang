/* Smallest Upi host program. Build from the repo root:
 *   make lib
 *   cc -Iinclude examples/embed/host.c -o /tmp/upi-host -Lbuild -lupi -lm
 * (add -lssl -lcrypto for a TLS build; `make install` + pkg-config
 * is the tidy way, see docs/EMBEDDING.md). */
#include <stdio.h>
#include "upi.h"

int main(int argc, char **argv) {
    printf("host: Upi %s\n", upi_version());
    if (argc > 1) return upi_run_file(argv[1], argc - 2, argv + 2);
    int status = upi_run_source(
        "to greet name:\n"
        "    give \"Hello \" + name\n"
        "show greet \"from inside your program\"\n", 0, NULL);
    printf("host: program finished with status %d\n", status);
    return status;
}
