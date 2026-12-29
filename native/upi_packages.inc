/* Git-URL packages, SHA-256 content hashes, and upi-lock.json.
 * Included from native/upi.c after the local package helpers.
 *
 * upi install <git-url>[#ref] clones with the system git binary
 * (https://, http://, or file://), checks out the optional tag,
 * branch, or commit, copies the package, and records the resolved
 * commit plus a content SHA-256 in ./upi-lock.json. A later
 * `upi install` with no arguments reinstalls from the lockfile and
 * fails if the clone or the installed tree does not match. Local
 * directory and UPI_REGISTRY installs keep working and also record
 * a content hash so a tampered upi_modules/ tree is rejected. */

#define SHA256_HEX 65
#define MAX_LOCK_PACKAGES 128

typedef struct {
    uint32_t state[8];
    uint64_t bits;
    unsigned char buf[64];
    size_t nbuf;
} Sha256;

typedef struct {
    char name[128];
    char version[64];
    char source[1024];
    char ref[256];
    char commit[64];
    char sha256[SHA256_HEX];
} LockPkg;

static LockPkg lock_pkgs[MAX_LOCK_PACKAGES];
static int n_lock_pkgs = 0;

static const uint32_t sha256_k[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

static uint32_t sha256_rotr(uint32_t x, int n) {
    return (x >> n) | (x << (32 - n));
}

static void sha256_init(Sha256 *s) {
    s->state[0] = 0x6a09e667; s->state[1] = 0xbb67ae85;
    s->state[2] = 0x3c6ef372; s->state[3] = 0xa54ff53a;
    s->state[4] = 0x510e527f; s->state[5] = 0x9b05688c;
    s->state[6] = 0x1f83d9ab; s->state[7] = 0x5be0cd19;
    s->bits = 0;
    s->nbuf = 0;
}

static void sha256_compress(Sha256 *s, const unsigned char block[64]) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = sha256_rotr(w[i - 15], 7) ^ sha256_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = sha256_rotr(w[i - 2], 17) ^ sha256_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->state[0]; b = s->state[1]; c = s->state[2]; d = s->state[3];
    e = s->state[4]; f = s->state[5]; g = s->state[6]; h = s->state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = sha256_rotr(e, 6) ^ sha256_rotr(e, 11) ^ sha256_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + sha256_k[i] + w[i];
        uint32_t S0 = sha256_rotr(a, 2) ^ sha256_rotr(a, 13) ^ sha256_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->state[0] += a; s->state[1] += b; s->state[2] += c; s->state[3] += d;
    s->state[4] += e; s->state[5] += f; s->state[6] += g; s->state[7] += h;
}

static void sha256_update(Sha256 *s, const void *data, size_t n) {
    const unsigned char *p = data;
    s->bits += (uint64_t)n * 8;
    while (n > 0) {
        size_t take = 64 - s->nbuf;
        if (take > n) take = n;
        memcpy(s->buf + s->nbuf, p, take);
        s->nbuf += take;
        p += take;
        n -= take;
        if (s->nbuf == 64) {
            sha256_compress(s, s->buf);
            s->nbuf = 0;
        }
    }
}

static void sha256_final(Sha256 *s, unsigned char out[32]) {
    s->buf[s->nbuf++] = 0x80;
    if (s->nbuf > 56) {
        while (s->nbuf < 64) s->buf[s->nbuf++] = 0;
        sha256_compress(s, s->buf);
        s->nbuf = 0;
    }
    while (s->nbuf < 56) s->buf[s->nbuf++] = 0;
    for (int i = 7; i >= 0; i--)
        s->buf[s->nbuf++] = (unsigned char)((s->bits >> (i * 8)) & 0xff);
    sha256_compress(s, s->buf);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(s->state[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->state[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->state[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s->state[i];
    }
}

static void sha256_hex(const unsigned char digest[32], char out[SHA256_HEX]) {
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0xf];
    }
    out[64] = 0;
}

static int sha256_file(Sha256 *s, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        sha256_update(s, buf, n);
    int ok = !ferror(f);
    fclose(f);
    return ok;
}

static int hash_collect(const char *root, const char *rel, char ***paths,
                        int *n, int *cap, int depth) {
    if (depth > 8) return 0;
    char dirpath[1024];
    if (rel[0]) {
        if (!path_join(dirpath, sizeof(dirpath), root, rel)) return 0;
    } else {
        if (strlen(root) >= sizeof(dirpath)) return 0;
        strcpy(dirpath, root);
    }
    DIR *dir = opendir(dirpath);
    if (!dir) return 0;
    struct dirent *entry;
    int ok = 1;
    while (ok && (entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        if (!strcmp(entry->d_name, "upi_modules") ||
            !strcmp(entry->d_name, ".git"))
            continue;
        char child_rel[1024], child_abs[1024];
        if (rel[0]) {
            if (!path_join(child_rel, sizeof(child_rel), rel, entry->d_name)) {
                ok = 0; break;
            }
        } else {
            if (strlen(entry->d_name) >= sizeof(child_rel)) { ok = 0; break; }
            strcpy(child_rel, entry->d_name);
        }
        if (!path_join(child_abs, sizeof(child_abs), root, child_rel)) {
            ok = 0; break;
        }
        struct stat st;
        if (lstat(child_abs, &st) != 0) { ok = 0; break; }
        if (S_ISLNK(st.st_mode)) { ok = 0; break; }
        if (S_ISDIR(st.st_mode)) {
            ok = hash_collect(root, child_rel, paths, n, cap, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            if (*n == *cap) {
                int next = *cap ? *cap * 2 : 32;
                char **grown = realloc(*paths, sizeof(char *) * (size_t)next);
                if (!grown) { ok = 0; break; }
                *paths = grown;
                *cap = next;
            }
            (*paths)[*n] = strdup(child_rel);
            if (!(*paths)[*n]) { ok = 0; break; }
            (*n)++;
            if (*n > 512) { ok = 0; break; }
        } else {
            ok = 0;
        }
    }
    closedir(dir);
    return ok;
}

static int cmp_path_ptr(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static int hash_package_dir(const char *root, char out[SHA256_HEX]) {
    char **paths = NULL;
    int n = 0, cap = 0;
    if (!hash_collect(root, "", &paths, &n, &cap, 0)) {
        for (int i = 0; i < n; i++) free(paths[i]);
        free(paths);
        return 0;
    }
    qsort(paths, (size_t)n, sizeof(char *), cmp_path_ptr);
    Sha256 s;
    sha256_init(&s);
    int ok = 1;
    for (int i = 0; i < n && ok; i++) {
        char abs[1024];
        sha256_update(&s, paths[i], strlen(paths[i]));
        sha256_update(&s, "", 1);
        if (!path_join(abs, sizeof(abs), root, paths[i]) || !sha256_file(&s, abs))
            ok = 0;
        sha256_update(&s, "", 1);
    }
    unsigned char digest[32];
    sha256_final(&s, digest);
    sha256_hex(digest, out);
    for (int i = 0; i < n; i++) free(paths[i]);
    free(paths);
    return ok;
}

static int is_git_url(const char *source) {
    return !strncmp(source, "https://", 8) ||
           !strncmp(source, "http://", 7) ||
           !strncmp(source, "file://", 7);
}

static int valid_git_url(const char *url) {
    if (!url[0] || strlen(url) > 800) return 0;
    if (!is_git_url(url)) return 0;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p <= 32 || *p == 127) return 0;
        if (strchr("\"'`$;&|<>(){}[]\\!*?\n\r", *p)) return 0;
    }
    return 1;
}

static int valid_git_ref(const char *ref) {
    if (!ref[0] || strlen(ref) > 200) return 0;
    if (ref[0] == '-' || strstr(ref, "..")) return 0;
    for (const unsigned char *p = (const unsigned char *)ref; *p; p++) {
        if (!(isalnum(*p) || strchr("-_./", *p))) return 0;
    }
    return 1;
}

static int valid_commit_sha(const char *sha) {
    size_t n = strlen(sha);
    if (n < 7 || n > 40) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isxdigit((unsigned char)sha[i])) return 0;
    return 1;
}

static void split_git_url(const char *source, char *url, size_t url_cap,
                          char *ref, size_t ref_cap) {
    const char *hash = strrchr(source, '#');
    ref[0] = 0;
    if (hash && hash != source) {
        size_t n = (size_t)(hash - source);
        if (n >= url_cap) n = url_cap - 1;
        memcpy(url, source, n);
        url[n] = 0;
        snprintf(ref, ref_cap, "%s", hash + 1);
    } else {
        snprintf(url, url_cap, "%s", source);
    }
}

#ifndef UPI_NO_PROCESS
static int run_argv(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            dup2(nullfd, STDOUT_FILENO);
            close(nullfd);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return 0;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int run_argv_capture(char *const argv[], char *out, size_t cap) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return 0;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            dup2(nullfd, STDERR_FILENO);
            close(nullfd);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pipefd[1]);
    size_t n = 0;
    while (n + 1 < cap) {
        ssize_t r = read(pipefd[0], out + n, cap - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    out[n] = 0;
    close(pipefd[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return 0;
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r'))
        out[--n] = 0;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

static int git_available(void) {
#ifdef UPI_NO_PROCESS
    return 0;
#else
    char *const argv[] = { "git", "--version", NULL };
    return run_argv(argv);
#endif
}

static int git_clone_url(const char *url, const char *dest) {
#ifdef UPI_NO_PROCESS
    (void)url; (void)dest;
    return 0;
#else
    setenv("GIT_TERMINAL_PROMPT", "0", 1);
    char *const argv[] = {
        "git", "-c", "protocol.file.allow=always",
        "clone", "--quiet", "--no-hardlinks", "--",
        (char *)url, (char *)dest, NULL
    };
    return run_argv(argv);
#endif
}

static int git_checkout(const char *repo, const char *ref) {
#ifdef UPI_NO_PROCESS
    (void)repo; (void)ref;
    return 0;
#else
    char *const argv[] = {
        "git", "-C", (char *)repo, "checkout", "--quiet", "--detach",
        (char *)ref, NULL
    };
    return run_argv(argv);
#endif
}

static int git_head_commit(const char *repo, char *out, size_t cap) {
#ifdef UPI_NO_PROCESS
    (void)repo; (void)out; (void)cap;
    return 0;
#else
    char *const argv[] = {
        "git", "-C", (char *)repo, "rev-parse", "HEAD", NULL
    };
    if (!run_argv_capture(argv, out, cap)) return 0;
    return valid_commit_sha(out);
#endif
}

static int make_temp_dir(char *out, size_t cap) {
#ifdef UPI_NO_PROCESS
    /* WASI has no mkdtemp / temp directories. */
    (void)out; (void)cap;
    return 0;
#else
    const char *tmpdir = getenv("TMPDIR");
    if (!tmpdir || !tmpdir[0]) tmpdir = "/tmp";
    if (snprintf(out, cap, "%s/upi-git-XXXXXX", tmpdir) >= (int)cap)
        return 0;
    return mkdtemp(out) != NULL;
#endif
}

static int json_escape_ok(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (*p < 32 || *p == '"' || *p == '\\') return 0;
    return 1;
}

static void read_lockfile(void) {
    n_lock_pkgs = 0;
    char text[65536];
    if (!read_small_file("upi-lock.json", text, sizeof(text))) return;
    const char *at = strstr(text, "\"packages\"");
    if (!at) return;
    at = strchr(at, '{');
    if (!at) return;
    at++;
    while (*at && n_lock_pkgs < MAX_LOCK_PACKAGES) {
        while (*at && *at != '"' && *at != '}') at++;
        if (*at != '"') break;
        LockPkg *pkg = &lock_pkgs[n_lock_pkgs];
        memset(pkg, 0, sizeof(*pkg));
        size_t n = 0;
        at++;
        while (*at && *at != '"' && n + 1 < sizeof(pkg->name))
            pkg->name[n++] = *at++;
        pkg->name[n] = 0;
        if (*at != '"') break;
        at++;
        const char *obj = strchr(at, '{');
        if (!obj) break;
        const char *end = strchr(obj, '}');
        if (!end) break;
        /* Parse known string fields inside this object. */
        char slice[4096];
        size_t slen = (size_t)(end - obj + 1);
        if (slen >= sizeof(slice)) break;
        memcpy(slice, obj, slen);
        slice[slen] = 0;
        /* Reuse manifest_field by writing a temp... parse inline. */
        const char *fields[] = { "version", "source", "ref", "commit", "sha256" };
        char *dests[] = { pkg->version, pkg->source, pkg->ref, pkg->commit, pkg->sha256 };
        size_t caps[] = { sizeof(pkg->version), sizeof(pkg->source), sizeof(pkg->ref),
                          sizeof(pkg->commit), sizeof(pkg->sha256) };
        for (int f = 0; f < 5; f++) {
            char needle[32];
            snprintf(needle, sizeof(needle), "\"%s\"", fields[f]);
            const char *p = strstr(slice, needle);
            if (!p) continue;
            p += strlen(needle);
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p != ':') continue;
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p != '"') continue;
            p++;
            size_t k = 0;
            while (*p && *p != '"' && k + 1 < caps[f]) dests[f][k++] = *p++;
            dests[f][k] = 0;
        }
        if (valid_package_name(pkg->name))
            n_lock_pkgs++;
        at = end + 1;
    }
}

static LockPkg *find_lock(const char *name) {
    for (int i = 0; i < n_lock_pkgs; i++)
        if (!strcmp(lock_pkgs[i].name, name)) return &lock_pkgs[i];
    return NULL;
}

static void set_lock(const LockPkg *in) {
    LockPkg *existing = find_lock(in->name);
    if (existing) {
        *existing = *in;
        return;
    }
    if (n_lock_pkgs < MAX_LOCK_PACKAGES)
        lock_pkgs[n_lock_pkgs++] = *in;
}

static void remove_lock(const char *name) {
    for (int i = 0; i < n_lock_pkgs; i++) {
        if (!strcmp(lock_pkgs[i].name, name)) {
            memmove(&lock_pkgs[i], &lock_pkgs[i + 1],
                    sizeof(LockPkg) * (size_t)(n_lock_pkgs - i - 1));
            n_lock_pkgs--;
            return;
        }
    }
}

static int write_lockfile(void) {
    FILE *f = fopen("upi-lock.json", "w");
    if (!f) return 0;
    fprintf(f, "{\n  \"lockfileVersion\": 1,\n  \"packages\": {");
    for (int i = 0; i < n_lock_pkgs; i++) {
        LockPkg *p = &lock_pkgs[i];
        if (!json_escape_ok(p->name) || !json_escape_ok(p->version) ||
            !json_escape_ok(p->source) || !json_escape_ok(p->ref) ||
            !json_escape_ok(p->commit) || !json_escape_ok(p->sha256)) {
            fclose(f);
            return 0;
        }
        fprintf(f, "%s\n    \"%s\": {\n", i ? "," : "", p->name);
        fprintf(f, "      \"version\": \"%s\",\n", p->version);
        fprintf(f, "      \"source\": \"%s\",\n", p->source);
        fprintf(f, "      \"ref\": \"%s\",\n", p->ref);
        fprintf(f, "      \"commit\": \"%s\",\n", p->commit);
        fprintf(f, "      \"sha256\": \"%s\"\n    }", p->sha256);
    }
    fprintf(f, "%s}\n}\n", n_lock_pkgs ? "\n  " : "");
    return fclose(f) == 0;
}

static int read_package_meta(const char *src, char *name, char *version,
                             char *main_file) {
    char manifest[1024];
    if (!path_join(manifest, sizeof(manifest), src, "upi-package.json") ||
        !file_exists(manifest)) {
        fprintf(stderr,
                "error: '%s' is not an Upi package "
                "(no upi-package.json in it)\n", src);
        return 0;
    }
    if (!manifest_field(manifest, "name", name, 128) ||
        !valid_package_name(name)) {
        fprintf(stderr, "error: bad or missing package name in %s\n",
                manifest);
        return 0;
    }
    if (!manifest_field(manifest, "version", version, 64))
        strcpy(version, "0.0.0");
    if (!valid_version_text(version)) {
        fprintf(stderr, "error: bad package version in %s\n", manifest);
        return 0;
    }
    if (!manifest_field(manifest, "main", main_file, 256))
        strcpy(main_file, "main.upi");
    if (main_file[0] == '/' || strstr(main_file, "..")) {
        fprintf(stderr, "error: bad package main file in %s\n", manifest);
        return 0;
    }
    char main_src[1024];
    if (!path_join(main_src, sizeof(main_src), src, main_file) ||
        !file_exists(main_src)) {
        fprintf(stderr, "error: package main file '%s' not found in %s\n",
                main_file, src);
        return 0;
    }
    return 1;
}

static int install_from_tree(const char *src, const char *source_label,
                             const char *ref, const char *commit,
                             int verify_lock) {
    char name[128], version[64], main_file[256];
    if (!read_package_meta(src, name, version, main_file)) return 1;
    char hash[SHA256_HEX];
    if (!hash_package_dir(src, hash)) {
        fprintf(stderr, "error: could not hash package '%s'\n", name);
        return 1;
    }
    read_lockfile();
    LockPkg *locked = find_lock(name);
    if (verify_lock && locked && locked->sha256[0]) {
        if (strcmp(locked->sha256, hash) != 0) {
            fprintf(stderr,
                    "error: package '%s' failed integrity check\n"
                    "lockfile sha256 %s\n"
                    "resolved sha256 %s\n"
                    "the package contents do not match upi-lock.json\n",
                    name, locked->sha256, hash);
            return 1;
        }
        if (commit && commit[0] && locked->commit[0] &&
            strcmp(locked->commit, commit) != 0) {
            fprintf(stderr,
                    "error: package '%s' commit mismatch\n"
                    "lockfile commit %s\n"
                    "resolved commit %s\n",
                    name, locked->commit, commit);
            return 1;
        }
    }
    char dest[1024];
    if (!path_join(dest, sizeof(dest), "upi_modules", name)) {
        fprintf(stderr, "error: package path too long\n");
        return 1;
    }
    if (dir_exists(dest)) {
        char installed[SHA256_HEX];
        if (verify_lock && locked && locked->sha256[0] &&
            hash_package_dir(dest, installed) &&
            strcmp(installed, locked->sha256) != 0) {
            fprintf(stderr,
                    "error: installed package '%s' was tampered with\n"
                    "lockfile sha256 %s\n"
                    "installed sha256 %s\n",
                    name, locked->sha256, installed);
            return 1;
        }
        delete_package_dir(dest, 0);
    }
    int count = 0;
    if (!copy_package_dir(src, dest, 0, &count)) {
        delete_package_dir(dest, 0);
        fprintf(stderr,
                "error: could not install '%s' "
                "(links, oversized files, and deep trees are refused)\n",
                name);
        return 1;
    }
    char copied[SHA256_HEX];
    if (!hash_package_dir(dest, copied) || strcmp(copied, hash) != 0) {
        delete_package_dir(dest, 0);
        fprintf(stderr, "error: installed package '%s' failed integrity check\n",
                name);
        return 1;
    }
    read_project_manifest();
    set_dependency(name, version);
    if (!write_project_manifest()) {
        fprintf(stderr, "error: installed, but cannot write upi.json\n");
        return 1;
    }
    LockPkg rec;
    memset(&rec, 0, sizeof(rec));
    snprintf(rec.name, sizeof(rec.name), "%s", name);
    snprintf(rec.version, sizeof(rec.version), "%s", version);
    snprintf(rec.source, sizeof(rec.source), "%s", source_label);
    snprintf(rec.ref, sizeof(rec.ref), "%s", ref ? ref : "");
    snprintf(rec.commit, sizeof(rec.commit), "%s", commit ? commit : "");
    snprintf(rec.sha256, sizeof(rec.sha256), "%s", hash);
    set_lock(&rec);
    if (!write_lockfile()) {
        fprintf(stderr, "error: installed, but cannot write upi-lock.json\n");
        return 1;
    }
    printf("installed %s %s into %s (%d file%s)\n", name, version, dest,
           count, count == 1 ? "" : "s");
    if (commit && commit[0])
        printf("locked %s at commit %s sha256 %s\n", name, commit, hash);
    else
        printf("locked %s sha256 %s\n", name, hash);
    printf("use it with: use \"%s\"\n", name);
    return 0;
}

static int install_git_url(const char *source, int verify_lock) {
#ifdef UPI_NO_PROCESS
    (void)verify_lock;
    fprintf(stderr,
            "error: Git package install is native only "
            "(not available in the browser playground): '%s'\n",
            source);
    return 1;
#else
    char url[1024], ref[256];
    split_git_url(source, url, sizeof(url), ref, sizeof(ref));
    if (!valid_git_url(url)) {
        fprintf(stderr, "error: bad git package URL '%s'\n", source);
        return 1;
    }
    if (ref[0] && !valid_git_ref(ref)) {
        fprintf(stderr, "error: bad git ref '%s'\n", ref);
        return 1;
    }
    if (!git_available()) {
        fprintf(stderr,
                "error: git is required to install from '%s'\n", url);
        return 1;
    }
    char tmp[1024];
    if (!make_temp_dir(tmp, sizeof(tmp))) {
        fprintf(stderr, "error: cannot create a temporary directory\n");
        return 1;
    }
    if (!git_clone_url(url, tmp)) {
        delete_package_dir(tmp, 0);
        fprintf(stderr, "error: cannot clone '%s'\n", url);
        return 1;
    }
    char name[128], version[64], main_file[256];
    if (!read_package_meta(tmp, name, version, main_file)) {
        delete_package_dir(tmp, 0);
        return 1;
    }
    read_lockfile();
    LockPkg *locked = find_lock(name);
    char locked_commit[64], locked_ref[256], locked_source[1024];
    locked_commit[0] = locked_ref[0] = locked_source[0] = 0;
    if (locked) {
        snprintf(locked_commit, sizeof(locked_commit), "%s", locked->commit);
        snprintf(locked_ref, sizeof(locked_ref), "%s", locked->ref);
        snprintf(locked_source, sizeof(locked_source), "%s", locked->source);
    }
    const char *checkout = ref;
    if (verify_lock && locked_commit[0]) {
        if (locked_source[0] && strcmp(locked_source, url) != 0 &&
            strcmp(locked_source, source) != 0) {
            delete_package_dir(tmp, 0);
            fprintf(stderr,
                    "error: package '%s' is locked to %s\n",
                    name, locked_source);
            return 1;
        }
        checkout = locked_commit;
    }
    if (checkout && checkout[0] && !git_checkout(tmp, checkout)) {
        delete_package_dir(tmp, 0);
        fprintf(stderr, "error: cannot check out '%s' from '%s'\n",
                checkout, url);
        return 1;
    }
    char commit[64];
    if (!git_head_commit(tmp, commit, sizeof(commit))) {
        delete_package_dir(tmp, 0);
        fprintf(stderr, "error: cannot resolve commit for '%s'\n", url);
        return 1;
    }
    int status = install_from_tree(tmp, url, ref[0] ? ref : locked_ref,
                                   commit, verify_lock);
    delete_package_dir(tmp, 0);
    return status;
#endif
}

static int resolve_local_source(const char *source, char *src, size_t cap) {
    if (dir_exists(source)) {
        if (strlen(source) >= cap) {
            fprintf(stderr, "error: package path too long\n");
            return 0;
        }
        strcpy(src, source);
        return 1;
    }
    const char *registry = getenv("UPI_REGISTRY");
    if (!registry || !registry[0]) registry = "registry";
    if (!valid_package_name(source) ||
        !path_join(src, cap, registry, source) ||
        !dir_exists(src)) {
        fprintf(stderr,
                "error: cannot find package '%s'\n"
                "install from a local package directory "
                "(upi install ./path/to/package), a Git URL "
                "(upi install https://example.com/pkg.git), or set "
                "UPI_REGISTRY to a local registry directory that "
                "contains it\n", source);
        return 0;
    }
    return 1;
}

static int cmd_install_locked(void) {
    read_lockfile();
    if (n_lock_pkgs == 0) {
        fprintf(stderr,
                "error: no upi-lock.json to install from\n"
                "usage: upi install <package-path-or-git-url>\n");
        return 1;
    }
    /* Copy lock entries first: install_from_tree rewrites the lockfile. */
    LockPkg snapshot[MAX_LOCK_PACKAGES];
    int n = n_lock_pkgs;
    memcpy(snapshot, lock_pkgs, sizeof(LockPkg) * (size_t)n);
    for (int i = 0; i < n; i++) {
        LockPkg *p = &snapshot[i];
        if (p->commit[0] || is_git_url(p->source)) {
            /* install_git_url checks out the locked commit and keeps
             * the original ref recorded in upi-lock.json. */
            if (install_git_url(p->source, 1) != 0) return 1;
        } else {
            char src[1024];
            if (!resolve_local_source(p->source, src, sizeof(src)))
                return 1;
            if (install_from_tree(src, p->source, "", "", 1) != 0)
                return 1;
        }
    }
    return 0;
}

static int cmd_install(const char *source) {
    if (!source || !source[0]) return cmd_install_locked();
    if (is_git_url(source) || strchr(source, '#')) {
        /* A local path never contains a URL scheme. '#' alone is not
         * enough: only treat as git when the URL form matches. */
        if (is_git_url(source))
            return install_git_url(source, 1);
    }
    char src[1024];
    if (!resolve_local_source(source, src, sizeof(src))) return 1;
    /* Local and registry installs refresh the lock hash so a package
     * author can reinstall after editing the source tree. */
    return install_from_tree(src, source, "", "", 0);
}
