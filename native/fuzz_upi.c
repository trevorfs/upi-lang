/* Fuzz target for the Upi tokenizer, parser, VM, JSON, and regex.
 *
 * libFuzzer:
 *   clang -O1 -g -fsanitize=fuzzer,address,undefined -DUPI_NO_MAIN \
 *     -o native/fuzz_upi native/fuzz_upi.c native/upi.c -lm -pthread
 *   ./native/fuzz_upi tests/fuzz/corpus
 *
 * The same entry point is used by tests/fuzz_driver.c, a deterministic
 * seeded mutator that runs in CI without libFuzzer.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>

#include "../include/upi.h"

#define FUZZ_MAX 65536

static int contains_word(const char *s, const char *word) {
    return strstr(s, word) != NULL;
}

static int safe_to_run(const char *src) {
    if (contains_word(src, "serve") || contains_word(src, "http") ||
        contains_word(src, "wait") || contains_word(src, "start") ||
        contains_word(src, "ask"))
        return 0;
    if (contains_word(src, "while") || contains_word(src, "repeat"))
        return 0;
    return 1;
}

static size_t escape_upi(const uint8_t *data, size_t size, char *out, size_t cap) {
    size_t n = 0;
    if (cap < 3) return 0;
    out[n++] = '"';
    for (size_t i = 0; i < size && n + 4 < cap; i++) {
        unsigned char c = data[i];
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c == '\n') {
            out[n++] = '\\';
            out[n++] = 'n';
        } else if (c == '\r') {
            out[n++] = '\\';
            out[n++] = 'r';
        } else if (c == '\t') {
            out[n++] = '\\';
            out[n++] = 't';
        } else if (c < 32 || c == 127) {
            continue;
        } else {
            out[n++] = (char)c;
        }
    }
    out[n++] = '"';
    out[n] = 0;
    return n;
}

static void hush_stdio(void) {
    int null_fd = open("/dev/null", O_RDWR);
    if (null_fd >= 0) {
        dup2(null_fd, STDOUT_FILENO);
        dup2(null_fd, STDERR_FILENO);
        dup2(null_fd, STDIN_FILENO);
        if (null_fd > 2) close(null_fd);
    }
}

static void run_one(const uint8_t *data, size_t size) {
    char *src = malloc(size + 1);
    if (!src) return;
    for (size_t i = 0; i < size; i++)
        src[i] = data[i] == 0 ? ' ' : (char)data[i];
    src[size] = 0;

    unsigned mode = (unsigned char)src[0] % 4;
    if (mode == 0) {
        upi_check_source(src);
        if (safe_to_run(src))
            upi_run_source(src, 0, NULL);
    } else if (mode == 1) {
        upi_check_source(src);
    } else if (mode == 2) {
        char lit[FUZZ_MAX * 2 + 8];
        char prog[FUZZ_MAX * 2 + 64];
        escape_upi(data, size > 2048 ? 2048 : size, lit, sizeof(lit));
        snprintf(prog, sizeof(prog), "show json of parse json %s\n", lit);
        upi_run_source(prog, 0, NULL);
    } else {
        char pat[2048];
        char text[2048];
        size_t split = size / 2;
        escape_upi(data, split > 512 ? 512 : split, pat, sizeof(pat));
        escape_upi(data + split, (size - split) > 512 ? 512 : (size - split),
                   text, sizeof(text));
        char prog[16384];
        snprintf(prog, sizeof(prog),
                 "show %s matches %s\nshow find %s in %s\n",
                 text, pat, pat, text);
        upi_run_source(prog, 0, NULL);
    }
    free(src);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size == 0 || size > FUZZ_MAX) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        hush_stdio();
        run_one(data, size);
        return 0;
    }
    if (pid == 0) {
        hush_stdio();
        alarm(2);
        run_one(data, size);
        _exit(0);
    }
    int status = 0;
    /* Bound each case so a hostile loop cannot stall CI. */
    for (int i = 0; i < 30; i++) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            if (WIFSIGNALED(status)) {
                int sig = WTERMSIG(status);
                if (sig != SIGALRM && sig != SIGKILL)
                    abort(); /* crash, ASan abort, etc. */
            }
            return 0;
        }
        usleep(100000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return 0;
}

#ifdef UPI_FUZZ_STANDALONE
int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <file>...\n", argv[0]);
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) {
            fprintf(stderr, "error: cannot open %s\n", argv[i]);
            return 1;
        }
        uint8_t buf[FUZZ_MAX];
        size_t n = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        LLVMFuzzerTestOneInput(buf, n);
    }
    return 0;
}
#endif
