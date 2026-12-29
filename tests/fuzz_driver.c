/* Deterministic seeded mutation runner for native/fuzz_upi.c.
 * Does not need libFuzzer. Usage:
 *   fuzz_driver <corpus-dir> [iterations] [seed]
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define MAX_CORPUS 256
#define FUZZ_INPUT_MAX 65536

static uint32_t rng_state = 1;
static uint32_t rng(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

static int load_file(const char *path, uint8_t *buf, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    *n = fread(buf, 1, FUZZ_INPUT_MAX, f);
    fclose(f);
    return 1;
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "tests/fuzz/corpus";
    int iterations = argc > 2 ? atoi(argv[2]) : 200;
    unsigned seed = argc > 3 ? (unsigned)atoi(argv[3]) : 1;
    rng_state = seed ? seed : 1;

    uint8_t *corpus[MAX_CORPUS];
    size_t lens[MAX_CORPUS];
    int ncorpus = 0;
    DIR *d = opendir(dir);
    if (!d) {
        fprintf(stderr, "error: cannot open corpus %s\n", dir);
        return 1;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && ncorpus < MAX_CORPUS) {
        if (ent->d_name[0] == '.') continue;
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        uint8_t *buf = malloc(FUZZ_INPUT_MAX);
        size_t n = 0;
        if (!buf || !load_file(path, buf, &n)) {
            free(buf);
            continue;
        }
        corpus[ncorpus] = buf;
        lens[ncorpus] = n;
        ncorpus++;
        LLVMFuzzerTestOneInput(buf, n);
    }
    closedir(d);
    if (ncorpus == 0) {
        fprintf(stderr, "error: empty corpus %s\n", dir);
        return 1;
    }

    uint8_t mut[FUZZ_INPUT_MAX];
    for (int i = 0; i < iterations; i++) {
        int pick = (int)(rng() % (uint32_t)ncorpus);
        size_t n = lens[pick];
        memcpy(mut, corpus[pick], n);
        int edits = 1 + (int)(rng() % 8);
        for (int e = 0; e < edits; e++) {
            unsigned op = rng() % 5;
            if (op == 0 && n > 0) {
                mut[rng() % n] = (uint8_t)rng();
            } else if (op == 1 && n + 1 < FUZZ_INPUT_MAX) {
                size_t at = n ? rng() % (n + 1) : 0;
                memmove(mut + at + 1, mut + at, n - at);
                mut[at] = (uint8_t)rng();
                n++;
            } else if (op == 2 && n > 1) {
                size_t at = rng() % n;
                memmove(mut + at, mut + at + 1, n - at - 1);
                n--;
            } else if (op == 3 && n > 0) {
                mut[rng() % n] ^= (uint8_t)(1u << (rng() % 8));
            } else if (ncorpus > 1 && n + 8 < FUZZ_INPUT_MAX) {
                int other = (int)(rng() % (uint32_t)ncorpus);
                size_t take = lens[other] > 16 ? 16 : lens[other];
                memcpy(mut + n, corpus[other], take);
                n += take;
            }
        }
        LLVMFuzzerTestOneInput(mut, n);
    }

    for (int i = 0; i < ncorpus; i++) free(corpus[i]);
    printf("fuzz: %d corpus files, %d mutations, seed %u, ok\n",
           ncorpus, iterations, seed);
    return 0;
}
