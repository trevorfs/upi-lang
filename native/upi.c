/*
 * Upi native interpreter v1.1.2
 *
 * A small sentence-like language. This interpreter is written in C and
 * compiled to a standalone binary; it does not need Python at runtime.
 * The whole program is tokenized and parsed into an AST, the AST is
 * compiled to bytecode, and a stack VM executes the bytecode. The old
 * tree-walking executor is still available with --tree for comparison.
 *
 * Syntax:
 *   let name be "lopan"
 *   show "Hello" then name
 *   to add a and b:
 *       give a + b
 *   show add(2, 3)
 *   when 5 > 3:
 *       show "five wins"
 *   otherwise:
 *       show "no"
 *   repeat 3 times:
 *       show "Upi lives"
 *   while guess != secret:
 *       ask guess
 *   let scores be list of 10 and 20 and 30
 *   add 40 to scores
 *   show length of scores then item 2 of scores
 *   for each score in scores:
 *       show score
 *   show uppercase of name
 *   when name contains "pan":
 *       show "yes"
 *   write "hello\n" to file "note.txt"
 *   let text be read file "note.txt"
 *   let user be parse json "{\"name\": \"lopan\", \"age\": 30}"
 *   show field "name" of user
 *   show json of user
 *   let start be date "2026-12-28"
 *   show start + 7 days
 *   show weekday of start then days between start and today
 *   let reply be http get "https://example.com/hello"
 *   show field "status" of reply then field "body" of reply
 *   let saved be http post json "http://127.0.0.1:8765/echo" with user
 *   to handle request:
 *       give "<h1>Hello from Upi</h1>"
 *   serve website on port 8080 with handle
 *
 * HTTPS needs a TLS build (OpenSSL): compile with -DUPI_WITH_TLS and
 * link -lssl -lcrypto (plain `make` does this; `make TLS=0` builds
 * http-only). A build without TLS rejects https:// URLs with a clear
 * error; it never silently downgrades them to http://.
 *
 * Blocks are determined by indentation depth. Blank lines and comment
 * lines (starting with #) never end a block.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#if defined(__wasi__) || defined(__EMSCRIPTEN__)
/* Browser/WASI build (playground WebAssembly): no sockets, no
 * subprocesses. http get/post, serve website, Git package clone,
 * and upi build stay parseable but fail with a clear native-only
 * error, exactly like the JS playground did. */
#define UPI_NO_NETWORK 1
#define UPI_NO_PROCESS 1
#else
#include <sys/wait.h>
#endif
#ifndef UPI_NO_NETWORK
#include <netdb.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#endif
#include <dirent.h>
#include <sys/stat.h>
#ifndef UPI_NO_NETWORK
#include <signal.h>
#endif
#include <sys/types.h>
#include <setjmp.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#if !defined(__wasi__) && !defined(__EMSCRIPTEN__)
#include <pthread.h>
#include <dlfcn.h>
#define UPI_HAVE_THREADS 1
#define UPI_HAVE_GPU 1
#endif
#ifdef UPI_WITH_TLS
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#endif

/* ---- limits ----
 * Program size, variables, functions, lists, records, and runtime
 * strings grow with the workload. Exceeding remaining safety caps
 * (names, HTTP headers, JSON depth, call depth) is a clear error.
 * Allocation failure is "out of memory". */
#define MAX_PARAMS  8
#define MAX_NAME    63
#define MAX_FIELD_NAME 1024
#define MAX_URL     8192
#define MAX_HEADER_VALUE 8192
#define MAX_HTTP_HEADERS 1024
#define MAX_DEPTH   512
#define MAX_JSON_DEPTH 64
#define MAX_PARSE_DEPTH 128
/* HTTP still has a safety cap so a hostile peer cannot force an
 * unbounded allocation. Language strings themselves grow until OOM. */
#define MAX_HTTP_RAW (64 * 1024 * 1024)
#define MAX_HTTP_REQUEST_BODY MAX_HTTP_RAW
#define HTTP_TIMEOUT_SECONDS 10
#define MAX_HTTP_REDIRECTS 5
#define MAX_SAFE_INTEGER 9007199254740991.0
#define MAX_TYPE    255

/* ---- values ---- */
typedef struct Value Value;
typedef struct {
    int n;
    int cap;
    int refs;      /* copy-on-write reference count */
    Value *items;
} List;
typedef struct {
    int n;
    int cap;
    int refs;      /* copy-on-write reference count */
    char **keys;   /* heap-owned, insertion order */
    Value *items;
    int *hash;     /* open-addressing index: field index + 1, 0 empty */
    int hash_cap;
} Record;
/* A value is exactly one kind: a plain number, text, a list, a
 * record, nothing (JSON null), or a date/time moment (num is epoch
 * seconds, UTC). One kind word and one shared heap-pointer slot keep
 * copying a Value on the VM stack cheap. */
typedef enum { VK_NUM, VK_STR, VK_LIST, VK_RECORD, VK_NULL, VK_TIME } ValueKind;
typedef struct { int refs; double secs; } TimeBox;
/* IEEE-754 NaN-boxed 8-byte Value (down from 24 bytes: 3x smaller).
 * Heap pointers must fit in 48 bits. Supported targets: x86-64 and
 * ARM64 with <=48-bit virtual addresses, and 32-bit targets including
 * wasm32. Virtual-address width is a runtime property, so compile-time
 * checks only cover pointer width and the 48-bit mask. v_box_ptr is
 * the enforcer: a pointer outside that range dies with
 * "pointer exceeds 48-bit NaN-boxing range" instead of truncating. */
struct Value {
    uint64_t bits;
};
#define V_QNAN     0xFFF8000000000000ULL
#define V_TAG_MSK  0xFFFF000000000000ULL
#define V_PTR_MSK  0x0000FFFFFFFFFFFFULL
#define V_TAG_NULL (V_QNAN | (0ULL << 48))
#define V_TAG_STR  (V_QNAN | (1ULL << 48))
#define V_TAG_LIST (V_QNAN | (2ULL << 48))
#define V_TAG_REC  (V_QNAN | (3ULL << 48))
#define V_TAG_TIME (V_QNAN | (4ULL << 48))
_Static_assert(sizeof(void *) == 8 || sizeof(void *) == 4,
               "NaN-boxing supports only 32- or 64-bit pointers");
_Static_assert(V_PTR_MSK == 0x0000FFFFFFFFFFFFULL,
               "NaN-box pointer mask must be 48 bits");

static inline int v_kind(Value v) {
    if ((v.bits & V_QNAN) != V_QNAN) return VK_NUM;
    switch (v.bits & V_TAG_MSK) {
    case V_TAG_STR:  return VK_STR;
    case V_TAG_LIST: return VK_LIST;
    case V_TAG_REC:  return VK_RECORD;
    case V_TAG_TIME: return VK_TIME;
    default:         return VK_NULL;
    }
}
static inline void *v_ptr(Value v) { return (void *)(uintptr_t)(v.bits & V_PTR_MSK); }
static inline char *v_str(Value v) { return (char *)v_ptr(v); }
static inline List *v_list(Value v) { return (List *)v_ptr(v); }
static inline Record *v_rec(Value v) { return (Record *)v_ptr(v); }
static inline double v_num(Value v) {
    if ((v.bits & V_TAG_MSK) == V_TAG_TIME) return ((TimeBox *)v_ptr(v))->secs;
    double d;
    memcpy(&d, &v.bits, sizeof(d));
    return d;
}
static void die(const char *msg);
static inline Value v_box_ptr(uint64_t tag, void *p) {
    /* Compare against the mask rather than shifting by 48: a 32-bit
     * uintptr_t (wasm32) cannot be shifted by 48 without undefined behavior. */
    if (((uint64_t)(uintptr_t)p & ~V_PTR_MSK) != 0)
        die("pointer exceeds 48-bit NaN-boxing range");
    Value v;
    v.bits = tag | ((uint64_t)(uintptr_t)p & V_PTR_MSK);
    return v;
}

typedef struct {
    char name[MAX_NAME + 1];
    Value value;
    int scope;     /* 0 = module/top level, >0 = one function call */
} Var;

typedef struct Stmt Stmt;
typedef struct Chunk Chunk;
typedef struct {
    char name[MAX_NAME + 1];
    char params[MAX_PARAMS][MAX_NAME + 1];
    char param_types[MAX_PARAMS][MAX_TYPE + 1]; /* optional annotations */
    char ret_type[MAX_TYPE + 1];               /* optional giving TYPE */
    int arity;
    int variadic;  /* last parameter collects the rest into a list */
    int defined;   /* definition statement has executed */
    Stmt **body;   /* statement AST, owned by the definition statement */
    int nbody;
    Chunk *chunk;  /* compiled bytecode body (VM mode) */
} Func;

typedef struct {
    char *text; /* heap-owned source line */
    int indent;
    int lineno;
    int blank; /* empty or comment-only */
    int file_idx;
} Line;
static void die(const char *msg);
static char **source_files = NULL;
static int n_source_files = 0, cap_source_files = 0;
static int source_file_idx(const char *path) {
    for (int i = 0; i < n_source_files; i++)
        if (!strcmp(source_files[i], path)) return i;
    if (n_source_files == cap_source_files) {
        int cap = cap_source_files ? cap_source_files * 2 : 16;
        char **grown = realloc(source_files, sizeof(char *) * (size_t)cap);
        if (!grown) die("out of memory");
        source_files = grown;
        cap_source_files = cap;
    }
    source_files[n_source_files] = strdup(path);
    if (!source_files[n_source_files]) die("out of memory");
    return n_source_files++;
}

static Var **vars = NULL;
static int nvars = 0, cap_vars = 0;
/* Names declared with global name be value: writes inside functions
 * persist instead of being rolled back with the locals. */
static char **global_names = NULL;
static int n_global_names = 0, cap_global_names = 0;
static int is_global_name(const char *name) {
    for (int i = 0; i < n_global_names; i++)
        if (!strcmp(global_names[i], name)) return 1;
    return 0;
}
static void mark_global_name(const char *name) {
    if (is_global_name(name)) return;
    if (n_global_names == cap_global_names) {
        int cap = cap_global_names ? cap_global_names * 2 : 16;
        char **grown = realloc(global_names, sizeof(char *) * (size_t)cap);
        if (!grown) die("out of memory");
        global_names = grown;
        cap_global_names = cap;
    }
    global_names[n_global_names] = strdup(name);
    if (!global_names[n_global_names]) die("out of memory");
    n_global_names++;
}
static Func **funcs = NULL;
static int nfuncs = 0, cap_funcs = 0;
static Line *lines = NULL;
static int nlines = 0, cap_lines = 0;

static Func *new_func_slot(void) {
    if (nfuncs == cap_funcs) {
        int cap = cap_funcs ? cap_funcs * 2 : 16;
        Func **grown = realloc(funcs, sizeof(Func *) * (size_t)cap);
        if (!grown) die("out of memory");
        funcs = grown;
        cap_funcs = cap;
    }
    Func *f = calloc(1, sizeof(Func));
    if (!f) die("out of memory");
    funcs[nfuncs++] = f;
    return f;
}
static int func_index_of(const Func *f) {
    for (int i = 0; i < nfuncs; i++)
        if (funcs[i] == f) return i;
    return -1;
}
static void grow_lines(void) {
    if (nlines < cap_lines) return;
    int cap = cap_lines ? cap_lines * 2 : 64;
    Line *grown = realloc(lines, sizeof(Line) * (size_t)cap);
    if (!grown) die("out of memory");
    lines = grown;
    cap_lines = cap;
}

static int cur_line = 0;
static int cur_col = 0;
static const char *cur_file = NULL;
static int upi_check_mode = 0;
static int cur_scope = 0;
static int next_scope = 1;
static int loop_break = 0;
static int loop_continue = 0;
static int parse_loop_depth = 0;
/* Call stack for error traces: caller name/line/column/file per frame. */
#define MAX_CALL_STACK 512
static struct { char name[MAX_NAME + 1]; int line; int col; const char *file; } call_stack[MAX_CALL_STACK];
static int call_stack_depth = 0;
static void push_call_frame(const char *name) {
    if (call_stack_depth >= MAX_CALL_STACK) return;
    snprintf(call_stack[call_stack_depth].name, MAX_NAME + 1, "%s", name);
    call_stack[call_stack_depth].line = cur_line;
    call_stack[call_stack_depth].col = cur_col > 0 ? cur_col : 1;
    call_stack[call_stack_depth].file = cur_file;
    call_stack_depth++;
}
static void pop_call_frame(void) { if (call_stack_depth > 0) call_stack_depth--; }
/* try/otherwise handlers. die() longjmps to the innermost handler
 * instead of exiting; the handler restores execution state. */
typedef struct TryHandler {
    jmp_buf buf;
    int call_depth;
    int call_stack_depth;
    int vm_sp;
    int vm_ip;
    int error_slot;
    int scope;
    char message[1024];
    int line;
    const char *file;
    struct TryHandler *next;
} TryHandler;
static TryHandler *try_top = NULL;
static char last_error_message[1024];
static int last_error_line = 0;
static const char *last_error_file = NULL;
static char **prog_args = NULL;
static int n_prog_args = 0;
static int call_depth = 0;
static int returning = 0;
static Value return_value;

#define UPI_VERSION "1.1.2"

/* Embedding (see include/upi.h): when a host program runs Upi through
 * upi_run_source()/upi_run_file(), errors and the `exit` statement
 * longjmp back to the host with a status code instead of terminating
 * the host process. In the standalone binary these still exit(). */
static jmp_buf upi_embed_jump;
static int upi_embed_active = 0;
static int upi_embed_status = 0;
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noreturn))
#endif
static void upi_fail(int code) {
    fflush(stdout);
    if (upi_embed_active) {
        upi_embed_status = code;
        longjmp(upi_embed_jump, 1);
    }
    exit(code);
}

#ifdef UPI_HAVE_THREADS
static __thread int upi_http_worker = 0;
static __thread jmp_buf upi_http_worker_jump;
static __thread char upi_http_worker_error[1024];
static pthread_mutex_t upi_vm_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static void die(const char *msg) {
#ifdef UPI_HAVE_THREADS
    if (upi_http_worker) {
        snprintf(upi_http_worker_error, sizeof(upi_http_worker_error), "%s", msg);
        longjmp(upi_http_worker_jump, 1);
    }
#endif
    if (try_top) {
        snprintf(try_top->message, sizeof(try_top->message), "%s", msg);
        try_top->line = cur_line;
        try_top->file = cur_file;
        snprintf(last_error_message, sizeof(last_error_message), "%s", msg);
        last_error_line = cur_line;
        last_error_file = cur_file;
        longjmp(try_top->buf, 1);
    }
    if (cur_line > 0 && cur_file && cur_col > 0)
        fprintf(stderr, "error line %d column %d in %s: %s\n",
                cur_line, cur_col, cur_file, msg);
    else if (cur_line > 0 && cur_col > 0)
        fprintf(stderr, "error line %d column %d: %s\n", cur_line, cur_col, msg);
    else if (cur_line > 0 && cur_file)
        fprintf(stderr, "error line %d in %s: %s\n", cur_line, cur_file, msg);
    else if (cur_line > 0) fprintf(stderr, "error line %d: %s\n", cur_line, msg);
    else fprintf(stderr, "error: %s\n", msg);
    for (int i = call_stack_depth - 1; i >= 0; i--)
        fprintf(stderr, "  called from %s at line %d column %d%s%s\n",
                call_stack[i].name, call_stack[i].line,
                call_stack[i].col > 0 ? call_stack[i].col : 1,
                call_stack[i].file ? " in " : "",
                call_stack[i].file ? call_stack[i].file : "");
    upi_fail(1);
}
#include "upi_regex.h"
static void dief(const char *what, const char *name) {
    char buf[512];
    snprintf(buf, sizeof(buf), "%s '%s'", what, name);
    die(buf);
}

static inline double checked_arith(double result, double a, double b) {
    if (!isfinite(result)) die("number too large");
    /* Only an all-integer result beyond 2^53-1 can be inexact, so the
     * floor checks are only needed past that bound. */
    if (fabs(result) > MAX_SAFE_INTEGER &&
        a == floor(a) && b == floor(b) && result == floor(result))
        die("number too large to represent exactly");
    return result;
}
static Value make_num(double n) {
    Value v;
    if (isnan(n)) { v.bits = 0x7FF8000000000000ULL; return v; }
    memcpy(&v.bits, &n, sizeof(n));
    return v;
}
static Value make_null(void) {
    Value v; v.bits = V_TAG_NULL; return v;
}
/* Date/time moments are whole epoch seconds in UTC, years 0001-9999.
 * UTC (not local time) keeps native and playground results identical
 * on every machine, so tests never depend on the host timezone. */
#define MIN_TIME_SECONDS (-62135596800.0)  /* 0001-01-01 00:00:00 UTC */
#define MAX_TIME_SECONDS 253402300799.0    /* 9999-12-31 23:59:59 UTC */
static Value make_time(double seconds) {
    if (!isfinite(seconds) || seconds != floor(seconds))
        die("date/time needs whole seconds");
    if (seconds < MIN_TIME_SECONDS || seconds > MAX_TIME_SECONDS)
        die("date/time out of range (years 0001 to 9999)");
    TimeBox *tb = malloc(sizeof(TimeBox));
    if (!tb) die("out of memory");
    tb->refs = 1;
    tb->secs = seconds;
    return v_box_ptr(V_TAG_TIME, tb);
}
static int is_leap_year(int y) {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}
static int days_in_month(int y, int m) {
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    return days[m - 1] + (m == 2 && is_leap_year(y));
}
/* Civil date <-> epoch days (Howard Hinnant's algorithms), exact for
 * the whole supported range including dates before 1970. */
static long long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(long long z, int *y, int *m, int *d) {
    z += 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = (int)(z - era * 146097);
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : -9);
    *y = (int)(yoe + era * 400) + (*m <= 2);
}
typedef struct { int year, month, day, hour, minute, second, weekday; } DateParts;
static DateParts time_parts(double seconds) {
    long long total = (long long)seconds;
    long long days = total / 86400;
    long long rem = total % 86400;
    if (rem < 0) { rem += 86400; days--; }
    DateParts out;
    civil_from_days(days, &out.year, &out.month, &out.day);
    out.hour = (int)(rem / 3600);
    out.minute = (int)((rem % 3600) / 60);
    out.second = (int)(rem % 60);
    /* 1970-01-01 was a Thursday; weekday 0 is Sunday. */
    out.weekday = (int)(((days % 7) + 11) % 7);
    return out;
}
/* SDS-style refcounted string: header sits immediately before v_str(v) so
 * all C string readers work unchanged while clone_value is O(1) refs++
 * and uniquely-owned strings support FBIP in-place append. */
typedef struct {
    int refs;
    size_t len;
    size_t cap;
    char data[];
} StrHdr;
#define STR_HDR(s) ((StrHdr *)((char *)(s) - offsetof(StrHdr, data)))

static Value make_str_len(const char *s, size_t len) {
    StrHdr *h = malloc(sizeof(StrHdr) + len + 1);
    if (!h) die("out of memory");
    h->refs = 1;
    h->len = len;
    h->cap = len + 1;
    if (len) memcpy(h->data, s, len);
    h->data[len] = 0;
    return v_box_ptr(V_TAG_STR, h->data);
}
static Value make_str(const char *s) {
    return make_str_len(s, strlen(s));
}
static void str_append_inplace(Value *target, const char *sb, size_t lb) {
    StrHdr *h = STR_HDR(v_str(*target));
    int self_alias = (sb >= h->data && sb <= h->data + h->len);
    size_t self_off = self_alias ? (size_t)(sb - h->data) : 0;
    size_t need = h->len + lb + 1;
    if (need > h->cap) {
        size_t ncap = h->cap ? h->cap * 2 : 32;
        while (ncap < need) ncap *= 2;
        StrHdr *g = realloc(h, sizeof(StrHdr) + ncap);
        if (!g) die("out of memory");
        h = g;
        h->cap = ncap;
        *target = v_box_ptr(V_TAG_STR, h->data);
        if (self_alias) sb = h->data + self_off;
    }
    if (lb) memcpy(h->data + h->len, sb, lb);
    h->len += lb;
    h->data[h->len] = 0;
}
static Value clone_value(Value v);
static Value deep_clone_value(Value v);
static void free_value(Value v) {
    if (v_kind(v) == VK_TIME && v_ptr(v)) {
        TimeBox *tb = (TimeBox *)v_ptr(v);
        if (--tb->refs <= 0) free(tb);
        return;
    }
    if ((v_kind(v) == VK_STR) && v_str(v)) {
        StrHdr *h = STR_HDR(v_str(v));
        if (--h->refs <= 0) free(h);
    }
    if ((v_kind(v) == VK_LIST) && v_list(v)) {
        if (--v_list(v)->refs > 0) return;
        for (int i = 0; i < v_list(v)->n; i++) free_value(v_list(v)->items[i]);
        free(v_list(v)->items);
        free(v_list(v));
    }
    if ((v_kind(v) == VK_RECORD) && v_rec(v)) {
        if (--v_rec(v)->refs > 0) return;
        for (int i = 0; i < v_rec(v)->n; i++) {
            free(v_rec(v)->keys[i]);
            free_value(v_rec(v)->items[i]);
        }
        free(v_rec(v)->keys);
        free(v_rec(v)->items);
        free(v_rec(v)->hash);
        free(v_rec(v));
    }
}
/* Copy-on-write: assignment shares lists/records (clone_value only
 * bumps refs); the first mutation through ensure_unique makes a
 * private deep copy, so observable semantics stay value semantics. */
static void ensure_unique(Value *v) {
    if ((v_kind(*v) == VK_LIST && v_list(*v) && v_list(*v)->refs > 1) ||
        (v_kind(*v) == VK_RECORD && v_rec(*v) && v_rec(*v)->refs > 1)) {
        Value copy = deep_clone_value(*v);
        free_value(*v);
        *v = copy;
    }
}
static Value make_list(void) {
    List *l = malloc(sizeof(List));
    if (!l) die("out of memory");
    l->n = 0; l->cap = 0; l->refs = 1; l->items = NULL;
    return v_box_ptr(V_TAG_LIST, l);
}
static void list_grow(List *l) {
    if (l->n < l->cap) return;
    int cap = l->cap ? l->cap * 2 : 8;
    if (cap < l->cap) die("out of memory");
    Value *items = realloc(l->items, sizeof(Value) * (size_t)cap);
    if (!items) die("out of memory");
    l->items = items; l->cap = cap;
}
static void list_push(List *l, Value item) {
    list_grow(l);
    l->items[l->n++] = clone_value(item);
}
static Value make_record(void) {
    Record *r = malloc(sizeof(Record));
    if (!r) die("out of memory");
    r->n = 0; r->cap = 0; r->refs = 1;
    r->keys = NULL; r->items = NULL;
    r->hash = NULL; r->hash_cap = 0;
    return v_box_ptr(V_TAG_REC, r);
}
static unsigned record_hash_key(const char *s) {
    unsigned h = 5381;
    while (*s) h = h * 33 + (unsigned char)*s++;
    return h;
}
static void record_rehash(Record *r) {
    if (r->n < 8) {
        free(r->hash);
        r->hash = NULL;
        r->hash_cap = 0;
        return;
    }
    int cap = 16;
    while (cap * 7 < r->n * 10) cap *= 2;
    int *table = calloc(cap, sizeof(int));
    if (!table) die("out of memory");
    for (int i = 0; i < r->n; i++) {
        unsigned at = record_hash_key(r->keys[i]) & (unsigned)(cap - 1);
        while (table[at]) at = (at + 1) & (unsigned)(cap - 1);
        table[at] = i + 1;
    }
    free(r->hash);
    r->hash = table;
    r->hash_cap = cap;
}
static void record_hash_insert(Record *r, int idx) {
    if (r->n < 8) return;
    if (!r->hash_cap || r->n * 10 >= r->hash_cap * 7) {
        record_rehash(r);
        return;
    }
    unsigned at = record_hash_key(r->keys[idx]) & (unsigned)(r->hash_cap - 1);
    while (r->hash[at]) at = (at + 1) & (unsigned)(r->hash_cap - 1);
    r->hash[at] = idx + 1;
}
static int record_find(const Record *r, const char *key) {
    if (r->hash_cap > 0) {
        unsigned at = record_hash_key(key) & (unsigned)(r->hash_cap - 1);
        while (r->hash[at]) {
            int i = r->hash[at] - 1;
            if (!strcmp(r->keys[i], key)) return i;
            at = (at + 1) & (unsigned)(r->hash_cap - 1);
        }
        return -1;
    }
    for (int i = 0; i < r->n; i++)
        if (!strcmp(r->keys[i], key)) return i;
    return -1;
}
/* Set a field, copying the value. An existing key keeps its position
 * (JSON duplicate keys: last value wins, first position stays). */
static void record_set(Record *r, const char *key, Value item) {
    if (strlen(key) > MAX_FIELD_NAME) die("field name too long");
    int at = record_find(r, key);
    if (at >= 0) {
        free_value(r->items[at]);
        r->items[at] = clone_value(item);
        return;
    }
    if (r->n == r->cap) {
        int cap = r->cap ? r->cap * 2 : 8;
        if (cap < r->cap) die("out of memory");
        char **keys = realloc(r->keys, sizeof(char *) * (size_t)cap);
        if (!keys) die("out of memory");
        r->keys = keys;
        Value *items = realloc(r->items, sizeof(Value) * (size_t)cap);
        if (!items) die("out of memory");
        r->items = items; r->cap = cap;
    }
    r->keys[r->n] = strdup(key);
    if (!r->keys[r->n]) die("out of memory");
    r->items[r->n] = clone_value(item);
    r->n++;
    record_hash_insert(r, r->n - 1);
}
/* Append taking ownership of item (no clone). The caller must not use
 * or free item afterwards. */
static void list_push_owned(List *l, Value item) {
    list_grow(l);
    l->items[l->n++] = item;
}
/* record_set taking ownership of item (no clone). */
static void record_set_owned(Record *r, const char *key, Value item) {
    if (strlen(key) > MAX_FIELD_NAME) die("field name too long");
    int at = record_find(r, key);
    if (at >= 0) {
        free_value(r->items[at]);
        r->items[at] = item;
        return;
    }
    if (r->n == r->cap) {
        int cap = r->cap ? r->cap * 2 : 8;
        if (cap < r->cap) die("out of memory");
        char **keys = realloc(r->keys, sizeof(char *) * cap);
        if (!keys) die("out of memory");
        r->keys = keys;
        Value *items = realloc(r->items, sizeof(Value) * cap);
        if (!items) die("out of memory");
        r->items = items; r->cap = cap;
    }
    r->keys[r->n] = strdup(key);
    if (!r->keys[r->n]) die("out of memory");
    r->items[r->n] = item;
    r->n++;
    record_hash_insert(r, r->n - 1);
}
static Value clone_value(Value v) {
    if ((v_kind(v) == VK_STR) && v_str(v)) { STR_HDR(v_str(v))->refs++; return v; }
    if ((v_kind(v) == VK_LIST)) { v_list(v)->refs++; return v; }
    if ((v_kind(v) == VK_RECORD)) { v_rec(v)->refs++; return v; }
    if ((v_kind(v) == VK_TIME)) { ((TimeBox *)v_ptr(v))->refs++; return v; }
    return v; /* number or nothing */
}
static Value deep_clone_value(Value v) {
    if ((v_kind(v) == VK_TIME)) { ((TimeBox *)v_ptr(v))->refs++; return v; }
    if ((v_kind(v) == VK_STR) && v_str(v)) { STR_HDR(v_str(v))->refs++; return v; }
    if ((v_kind(v) == VK_LIST)) {
        Value out = make_list();
        for (int i = 0; i < v_list(v)->n; i++) {
            Value item = deep_clone_value(v_list(v)->items[i]);
            list_push_owned(v_list(out), item);
        }
        return out;
    }
    if ((v_kind(v) == VK_RECORD)) {
        Value out = make_record();
        for (int i = 0; i < v_rec(v)->n; i++) {
            Value item = deep_clone_value(v_rec(v)->items[i]);
            record_set_owned(v_rec(out), v_rec(v)->keys[i], item);
        }
        return out;
    }
    return v;
}
static int values_equal(Value a, Value b) {
    if ((v_kind(a) == VK_LIST) || (v_kind(b) == VK_LIST)) {
        if (!(v_kind(a) == VK_LIST) || !(v_kind(b) == VK_LIST) || v_list(a)->n != v_list(b)->n) return 0;
        for (int i = 0; i < v_list(a)->n; i++)
            if (!values_equal(v_list(a)->items[i], v_list(b)->items[i])) return 0;
        return 1;
    }
    if ((v_kind(a) == VK_RECORD) || (v_kind(b) == VK_RECORD)) {
        /* Field order does not matter for equality. */
        if (!(v_kind(a) == VK_RECORD) || !(v_kind(b) == VK_RECORD) || v_rec(a)->n != v_rec(b)->n) return 0;
        for (int i = 0; i < v_rec(a)->n; i++) {
            int at = record_find(v_rec(b), v_rec(a)->keys[i]);
            if (at < 0 ||
                !values_equal(v_rec(a)->items[i], v_rec(b)->items[at]))
                return 0;
        }
        return 1;
    }
    if ((v_kind(a) == VK_TIME) || (v_kind(b) == VK_TIME)) return (v_kind(a) == VK_TIME) && (v_kind(b) == VK_TIME) && v_num(a) == v_num(b);
    if ((v_kind(a) == VK_NULL) || (v_kind(b) == VK_NULL)) return (v_kind(a) == VK_NULL) && (v_kind(b) == VK_NULL);
    if ((v_kind(a) == VK_STR) && (v_kind(b) == VK_STR)) return !strcmp(v_str(a), v_str(b));
    if (!(v_kind(a) == VK_STR) && !(v_kind(b) == VK_STR)) return v_num(a) == v_num(b);
    return 0;
}

/* ---- dynamic text builder, JSON writing, display form ---- */
typedef struct { char *buf; size_t len; size_t cap; } StrBuf;
static void sb_putn(StrBuf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 128;
        while (cap < b->len + n + 1) {
            if (cap > (SIZE_MAX / 2)) die("out of memory");
            cap *= 2;
        }
        char *grown = realloc(b->buf, cap);
        if (!grown) die("out of memory");
        b->buf = grown; b->cap = cap;
    }
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = 0;
}
static void sb_puts(StrBuf *b, const char *s) { sb_putn(b, s, strlen(s)); }
static void sb_json_string(StrBuf *b, const char *s) {
    sb_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        char esc[8];
        switch (*p) {
        case '"': sb_puts(b, "\\\""); break;
        case '\\': sb_puts(b, "\\\\"); break;
        case '\n': sb_puts(b, "\\n"); break;
        case '\r': sb_puts(b, "\\r"); break;
        case '\t': sb_puts(b, "\\t"); break;
        case '\b': sb_puts(b, "\\b"); break;
        case '\f': sb_puts(b, "\\f"); break;
        default:
            if (*p < 0x20) {
                snprintf(esc, sizeof(esc), "\\u%04x", *p);
                sb_puts(b, esc);
            } else sb_putn(b, (const char *)p, 1);
        }
    }
    sb_puts(b, "\"");
}
/* spaced=0 is compact JSON ("json of x"); spaced=1 is the display form
 * used by show for lists and records. Strings are quoted and escaped in
 * both, nothing displays as "nothing" but writes as JSON null. */
static void value_repr(const Value *v, StrBuf *b, int spaced) {
    char num[64];
    if ((v_kind(*v) == VK_NULL)) { sb_puts(b, spaced ? "nothing" : "null"); return; }
    if ((v_kind(*v) == VK_TIME)) {
        DateParts t = time_parts(v_num(*v));
        if (spaced)
            snprintf(num, sizeof(num), "%04d-%02d-%02d %02d:%02d:%02d UTC",
                     t.year, t.month, t.day, t.hour, t.minute, t.second);
        else
            snprintf(num, sizeof(num), "\"%04d-%02d-%02dT%02d:%02d:%02dZ\"",
                     t.year, t.month, t.day, t.hour, t.minute, t.second);
        sb_puts(b, num);
        return;
    }
    if ((v_kind(*v) == VK_STR)) { sb_json_string(b, v_str(*v)); return; }
    if ((v_kind(*v) == VK_LIST)) {
        sb_puts(b, "[");
        for (int i = 0; i < v_list(*v)->n; i++) {
            if (i) sb_puts(b, spaced ? ", " : ",");
            value_repr(&v_list(*v)->items[i], b, spaced);
        }
        sb_puts(b, "]");
        return;
    }
    if ((v_kind(*v) == VK_RECORD)) {
        sb_puts(b, "{");
        for (int i = 0; i < v_rec(*v)->n; i++) {
            if (i) sb_puts(b, spaced ? ", " : ",");
            sb_json_string(b, v_rec(*v)->keys[i]);
            sb_puts(b, spaced ? ": " : ":");
            value_repr(&v_rec(*v)->items[i], b, spaced);
        }
        sb_puts(b, "}");
        return;
    }
    if (v_num(*v) == floor(v_num(*v)) && fabs(v_num(*v)) <= MAX_SAFE_INTEGER)
        snprintf(num, sizeof(num), "%lld", (long long)v_num(*v));
    else snprintf(num, sizeof(num), "%.15g", v_num(*v));
    sb_puts(b, num);
}

/* ---- JSON reading: text -> Upi value ----
 * Objects become records, arrays become lists, true/false become 1/0,
 * null becomes nothing. Strict grammar, clear errors with the character
 * position, depth and size limits instead of overflow. */
typedef struct { const char *s; int pos; } JsonParser;
static void json_die(JsonParser *j, const char *what) {
    char buf[256];
    snprintf(buf, sizeof(buf), "invalid json at character %d: %s",
             j->pos + 1, what);
    die(buf);
}
static void json_skip(JsonParser *j) {
    while (j->s[j->pos] == ' ' || j->s[j->pos] == '\t' ||
           j->s[j->pos] == '\n' || j->s[j->pos] == '\r') j->pos++;
}
static void json_put_utf8(char *out, int *len, int cap, unsigned cp, JsonParser *j) {
    char bytes[4];
    int n;
    if (cp < 0x80) { bytes[0] = (char)cp; n = 1; }
    else if (cp < 0x800) {
        bytes[0] = (char)(0xC0 | (cp >> 6));
        bytes[1] = (char)(0x80 | (cp & 0x3F)); n = 2;
    } else if (cp < 0x10000) {
        bytes[0] = (char)(0xE0 | (cp >> 12));
        bytes[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
    } else {
        bytes[0] = (char)(0xF0 | (cp >> 18));
        bytes[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        bytes[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[3] = (char)(0x80 | (cp & 0x3F)); n = 4;
    }
    if (*len + n > cap) json_die(j, "string too long");
    memcpy(out + *len, bytes, n);
    *len += n;
}
static unsigned json_hex4(JsonParser *j) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = j->s[j->pos];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else json_die(j, "bad \\u escape");
        j->pos++;
    }
    return v;
}
/* Parse a JSON string into out (cap + 1 bytes). */
static void json_string(JsonParser *j, char *out, int cap) {
    if (j->s[j->pos] != '"') json_die(j, "expected a string");
    j->pos++;
    int len = 0;
    for (;;) {
        unsigned char c = (unsigned char)j->s[j->pos];
        if (c == 0) json_die(j, "unterminated string");
        if (c == '"') { j->pos++; break; }
        if (c < 0x20) json_die(j, "control character in string");
        j->pos++;
        if (c != '\\') {
            if (len >= cap) json_die(j, "string too long");
            out[len++] = (char)c;
            continue;
        }
        char e = j->s[j->pos];
        if (e == 0) json_die(j, "unterminated string");
        j->pos++;
        switch (e) {
        case '"': case '\\': case '/':
            if (len >= cap) json_die(j, "string too long");
            out[len++] = e; break;
        case 'b': json_put_utf8(out, &len, cap, '\b', j); break;
        case 'f': json_put_utf8(out, &len, cap, '\f', j); break;
        case 'n': json_put_utf8(out, &len, cap, '\n', j); break;
        case 'r': json_put_utf8(out, &len, cap, '\r', j); break;
        case 't': json_put_utf8(out, &len, cap, '\t', j); break;
        case 'u': {
            unsigned cp = json_hex4(j);
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (j->s[j->pos] == '\\' && j->s[j->pos + 1] == 'u') {
                    j->pos += 2;
                    unsigned low = json_hex4(j);
                    if (low < 0xDC00 || low > 0xDFFF)
                        json_die(j, "bad surrogate pair");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else json_die(j, "lone surrogate in string");
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                json_die(j, "lone surrogate in string");
            }
            json_put_utf8(out, &len, cap, cp, j);
            break;
        }
        default: json_die(j, "bad escape in string");
        }
    }
    out[len] = 0;
}
static Value json_value(JsonParser *j, int depth);
static Value json_number(JsonParser *j) {
    int start = j->pos;
    if (j->s[j->pos] == '-') j->pos++;
    if (j->s[j->pos] == '0') j->pos++;
    else if (j->s[j->pos] >= '1' && j->s[j->pos] <= '9') {
        while (isdigit((unsigned char)j->s[j->pos])) j->pos++;
    } else json_die(j, "bad number");
    int integer = 1;
    if (j->s[j->pos] == '.') {
        integer = 0;
        j->pos++;
        if (!isdigit((unsigned char)j->s[j->pos])) json_die(j, "bad number");
        while (isdigit((unsigned char)j->s[j->pos])) j->pos++;
    }
    if (j->s[j->pos] == 'e' || j->s[j->pos] == 'E') {
        integer = 0;
        j->pos++;
        if (j->s[j->pos] == '+' || j->s[j->pos] == '-') j->pos++;
        if (!isdigit((unsigned char)j->s[j->pos])) json_die(j, "bad number");
        while (isdigit((unsigned char)j->s[j->pos])) j->pos++;
    }
    char buf[128];
    int len = j->pos - start;
    if (len >= (int)sizeof(buf)) json_die(j, "number too large");
    memcpy(buf, j->s + start, len);
    buf[len] = 0;
    errno = 0;
    double num = strtod(buf, NULL);
    if (errno == ERANGE || !isfinite(num)) json_die(j, "number too large");
    if (integer && fabs(num) > MAX_SAFE_INTEGER)
        die("number too large to represent exactly");
    return make_num(num == 0 ? 0 : num); /* normalize -0 */
}
static Value json_value(JsonParser *j, int depth) {
    if (depth > MAX_JSON_DEPTH) json_die(j, "nested too deeply");
    json_skip(j);
    char c = j->s[j->pos];
    if (c == '{') {
        j->pos++;
        Value out = make_record();
        json_skip(j);
        if (j->s[j->pos] == '}') { j->pos++; return out; }
        for (;;) {
            json_skip(j);
            char key[MAX_FIELD_NAME + 1];
            json_string(j, key, MAX_FIELD_NAME);
            json_skip(j);
            if (j->s[j->pos] != ':') json_die(j, "expected ':' after field name");
            j->pos++;
            Value item = json_value(j, depth + 1);
            record_set(v_rec(out), key, item);
            free_value(item);
            json_skip(j);
            if (j->s[j->pos] == ',') { j->pos++; continue; }
            if (j->s[j->pos] == '}') { j->pos++; return out; }
            json_die(j, "expected ',' or '}' in object");
        }
    }
    if (c == '[') {
        j->pos++;
        Value out = make_list();
        json_skip(j);
        if (j->s[j->pos] == ']') { j->pos++; return out; }
        for (;;) {
            Value item = json_value(j, depth + 1);
            list_push(v_list(out), item);
            free_value(item);
            json_skip(j);
            if (j->s[j->pos] == ',') { j->pos++; continue; }
            if (j->s[j->pos] == ']') { j->pos++; return out; }
            json_die(j, "expected ',' or ']' in array");
        }
    }
    if (c == '"') {
        if (j->s[j->pos] != '"') json_die(j, "expected a string");
        j->pos++;
        StrBuf sb = { NULL, 0, 0 };
        for (;;) {
            unsigned char ch = (unsigned char)j->s[j->pos];
            if (ch == 0) json_die(j, "unterminated string");
            if (ch == '"') { j->pos++; break; }
            if (ch < 0x20) json_die(j, "control character in string");
            j->pos++;
            if (ch != '\\') {
                char one = (char)ch;
                sb_putn(&sb, &one, 1);
                continue;
            }
            char e = j->s[j->pos];
            if (e == 0) json_die(j, "unterminated string");
            j->pos++;
            if (e == '"' || e == '\\' || e == '/') {
                sb_putn(&sb, &e, 1);
            } else if (e == 'b') sb_putn(&sb, "\b", 1);
            else if (e == 'f') sb_putn(&sb, "\f", 1);
            else if (e == 'n') sb_putn(&sb, "\n", 1);
            else if (e == 'r') sb_putn(&sb, "\r", 1);
            else if (e == 't') sb_putn(&sb, "\t", 1);
            else if (e == 'u') {
                unsigned cp = json_hex4(j);
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (j->s[j->pos] == '\\' && j->s[j->pos + 1] == 'u') {
                        j->pos += 2;
                        unsigned low = json_hex4(j);
                        if (low < 0xDC00 || low > 0xDFFF)
                            json_die(j, "bad surrogate pair");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else json_die(j, "lone surrogate in string");
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    json_die(j, "lone surrogate in string");
                }
                char bytes[4];
                int n = 0;
                if (cp < 0x80) { bytes[0] = (char)cp; n = 1; }
                else if (cp < 0x800) {
                    bytes[0] = (char)(0xC0 | (cp >> 6));
                    bytes[1] = (char)(0x80 | (cp & 0x3F)); n = 2;
                } else if (cp < 0x10000) {
                    bytes[0] = (char)(0xE0 | (cp >> 12));
                    bytes[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    bytes[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
                } else {
                    bytes[0] = (char)(0xF0 | (cp >> 18));
                    bytes[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
                    bytes[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    bytes[3] = (char)(0x80 | (cp & 0x3F)); n = 4;
                }
                sb_putn(&sb, bytes, (size_t)n);
            } else json_die(j, "bad escape in string");
        }
        Value out = make_str(sb.buf ? sb.buf : "");
        free(sb.buf);
        return out;
    }
    if (c == '-' || isdigit((unsigned char)c)) return json_number(j);
    if (!strncmp(j->s + j->pos, "true", 4)) { j->pos += 4; return make_num(1); }
    if (!strncmp(j->s + j->pos, "false", 5)) { j->pos += 5; return make_num(0); }
    if (!strncmp(j->s + j->pos, "null", 4)) { j->pos += 4; return make_null(); }
    json_die(j, c ? "unexpected character" : "unexpected end of json");
    return make_num(0);
}
static Value parse_json_text(const char *text) {
    JsonParser j = { text, 0 };
    Value v = json_value(&j, 0);
    json_skip(&j);
    if (j.s[j.pos] != 0) {
        free_value(v);
        json_die(&j, "extra characters after the json value");
    }
    return v;
}

/* Display text of a value as a fresh heap string (caller frees).
 * Heap, not a stack buffer, because text can now be 262144 chars. */
static char *value_to_text(const Value *v) {
    if ((v_kind(*v) == VK_STR)) {
        char *copy = strdup(v_str(*v));
        if (!copy) die("out of memory");
        return copy;
    }
    StrBuf b = { NULL, 0, 0 };
    value_repr(v, &b, 1);
    if (!b.buf) {
        b.buf = strdup("");
        if (!b.buf) die("out of memory");
    }
    return b.buf;
}
static int truthy(const Value *v) {
    if ((v_kind(*v) == VK_TIME)) return 1;
    if ((v_kind(*v) == VK_NULL)) return 0;
    if ((v_kind(*v) == VK_LIST)) return v_list(*v)->n > 0;
    if ((v_kind(*v) == VK_RECORD)) return v_rec(*v)->n > 0;
    return (v_kind(*v) == VK_STR) ? (v_str(*v)[0] != 0) : (v_num(*v) != 0);
}
static void print_value(const Value *v) {
    if ((v_kind(*v) == VK_STR)) { printf("%s", v_str(*v)); return; }
    StrBuf b = { NULL, 0, 0 };
    value_repr(v, &b, 1);
    printf("%s", b.buf);
    free(b.buf);
}

/* ---- variables ---- */
/* Lexical scoping: a function sees its own locals, then module
 * (top-level) variables and globals. It never sees a caller's
 * locals. Writes inside a function are local unless the name was
 * declared global. */
static Var *find_var_in_scope(const char *name, int scope) {
    for (int i = 0; i < nvars; i++)
        if (vars[i]->scope == scope && !strcmp(vars[i]->name, name))
            return vars[i];
    return NULL;
}
static Var *find_var(const char *name) {
    if (cur_scope != 0) {
        Var *local = find_var_in_scope(name, cur_scope);
        if (local) return local;
    }
    return find_var_in_scope(name, 0);
}
static Var *new_var(const char *name, int scope) {
    if (nvars == cap_vars) {
        int cap = cap_vars ? cap_vars * 2 : 64;
        Var **grown = realloc(vars, sizeof(Var *) * (size_t)cap);
        if (!grown) die("out of memory");
        vars = grown;
        cap_vars = cap;
    }
    Var *x = calloc(1, sizeof(Var));
    if (!x) die("out of memory");
    vars[nvars++] = x;
    strcpy(x->name, name);
    x->value = make_num(0);
    x->scope = scope;
    return x;
}
static void set_var(const char *name, Value v) {
    if (strlen(name) > MAX_NAME) die("name too long");
    Value copy = clone_value(v); /* copy-on-write share */
    int scope = (cur_scope != 0 && !is_global_name(name)) ? cur_scope : 0;
    Var *x = find_var_in_scope(name, scope);
    if (!x) x = new_var(name, scope);
    free_value(x->value);
    x->value = copy;
}
/* Mutation target: mutating a module list/record inside a function
 * works on a local copy-on-write shadow, so it does not leak,
 * unless the name is global. */
static Var *find_var_for_mutation(const char *name) {
    if (cur_scope != 0 && !is_global_name(name)) {
        Var *local = find_var_in_scope(name, cur_scope);
        if (local) return local;
        Var *module = find_var_in_scope(name, 0);
        if (!module) return NULL;
        Var *shadow = new_var(name, cur_scope);
        shadow->value = clone_value(module->value);
        return shadow;
    }
    return find_var_in_scope(name, 0);
}
static void set_local_var(const char *name, Value v) {
    Value copy = clone_value(v);
    Var *x = find_var_in_scope(name, cur_scope);
    if (!x) x = new_var(name, cur_scope);
    free_value(x->value);
    x->value = copy;
}
static void drop_scope_vars(int scope) {
    int kept = 0;
    for (int i = 0; i < nvars; i++) {
        if (vars[i]->scope == scope) {
            free_value(vars[i]->value);
            free(vars[i]);
        } else vars[kept++] = vars[i];
    }
    nvars = kept;
}
static Func *find_func(const char *name) {
    for (int i = 0; i < nfuncs; i++)
        if (!strcmp(funcs[i]->name, name)) return funcs[i];
    return NULL;
}
static int is_reserved(const char *s) {
    /* Core statement words and the true/false literals stay reserved.
     * Connectors (be, and, then, times, each, in, with, from, by,
     * many) and the operators and/or/not are contextual: they may be
     * names when they are not filling their keyword role. Builtin
     * words (length, date, item, ...) were already contextual. */
    static const char *kw[] = {"let","show","ask","when","otherwise","repeat",
        "while","to","give","true","false","for","exit","global",
        "try","break","continue","use","serve","wait",NULL};
    for (int i = 0; kw[i]; i++) if (!strcmp(s, kw[i])) return 1;
    return 0;
}

/* ---- tokenizer ---- */
typedef enum { T_END, T_NUM, T_STR, T_IDENT, T_OP, T_LPAREN, T_RPAREN, T_COMMA, T_COLON } TokKind;
typedef struct {
    TokKind kind;
    double num;
    int col; /* 1-based column in the original source line */
    char *text; /* heap-owned ident, operator, or string contents */
} Token;

typedef struct {
    Token *toks;
    int ntoks, captoks;
    int pos;
    int ast_nodes;
    int parse_depth;
    int no_of; /* parsing a field key / item index: 'of' ends it */
} Parser;

static void parser_clear_tokens(Parser *p) {
    for (int i = 0; i < p->ntoks; i++) free(p->toks[i].text);
    p->ntoks = 0;
}
static void free_parser(Parser *p) {
    if (!p) return;
    parser_clear_tokens(p);
    free(p->toks);
    free(p);
}
static Token *parser_next_slot(Parser *p) {
    if (p->ntoks == p->captoks) {
        int cap = p->captoks ? p->captoks * 2 : 32;
        Token *grown = realloc(p->toks, sizeof(Token) * (size_t)cap);
        if (!grown) die("out of memory");
        p->toks = grown;
        p->captoks = cap;
    }
    Token *t = &p->toks[p->ntoks];
    memset(t, 0, sizeof(*t));
    return t;
}
static void token_set_text(Token *t, const char *s, size_t n) {
    t->text = malloc(n + 1);
    if (!t->text) die("out of memory");
    memcpy(t->text, s, n);
    t->text[n] = 0;
}

static void tokenize_at(const char *src, Parser *p, int col_base) {
    parser_clear_tokens(p);
    p->pos = 0; p->ast_nodes = 0; p->parse_depth = 0; p->no_of = 0;
    const char *s = src;
    const char *origin = src;
    while (*s) {
        if (isspace((unsigned char)*s)) { s++; continue; }
        if (*s == '#') break; /* comment to end of line */
        Token *t = parser_next_slot(p);
        t->num = 0;
        t->col = col_base + (int)(s - origin);
        if (isdigit((unsigned char)*s) ||
            (*s == '.' && isdigit((unsigned char)s[1]))) {
            char *end;
            errno = 0;
            t->kind = T_NUM;
            token_set_text(t, "", 0);
            t->num = strtod(s, &end);
            if (errno == ERANGE || !isfinite(t->num))
                die("number too large");
            /* An integer literal must be exact: beyond 2^53-1 a double
             * silently rounds, so refuse instead of printing a wrong
             * value. Decimals and exponents keep double semantics. */
            int integer_literal = 1;
            for (const char *q = s; q < end; q++)
                if (*q == '.' || *q == 'e' || *q == 'E') integer_literal = 0;
            if (integer_literal && t->num > MAX_SAFE_INTEGER)
                die("number too large to represent exactly");
            s = end;
        } else if (*s == '"') {
            s++;
            t->kind = T_STR;
            size_t cap = 32, len = 0;
            char *buf = malloc(cap);
            if (!buf) die("out of memory");
            while (*s && *s != '"') {
                char c = *s++;
                if (c == '\\' && *s) {
                    char e = *s++;
                    c = (e == 'n') ? '\n' : (e == 't') ? '\t' : e;
                }
                if (len + 2 > cap) {
                    cap *= 2;
                    char *grown = realloc(buf, cap);
                    if (!grown) die("out of memory");
                    buf = grown;
                }
                buf[len++] = c;
            }
            if (*s != '"') die("unterminated string");
            s++;
            buf[len] = 0;
            t->text = buf;
        } else if (isalpha((unsigned char)*s) || *s == '_') {
            t->kind = T_IDENT;
            char name[MAX_NAME + 1];
            int len = 0;
            while (isalnum((unsigned char)*s) || *s == '_') {
                if (len >= MAX_NAME) die("name too long");
                name[len++] = *s++;
            }
            token_set_text(t, name, (size_t)len);
        } else if (*s == '(') { t->kind = T_LPAREN; token_set_text(t, "(", 1); s++; }
        else if (*s == ')') { t->kind = T_RPAREN; token_set_text(t, ")", 1); s++; }
        else if (*s == ',') { t->kind = T_COMMA; token_set_text(t, ",", 1); s++; }
        else if (*s == ':') { t->kind = T_COLON; token_set_text(t, ":", 1); s++; }
        else if ((s[0] == '=' && s[1] == '=') || (s[0] == '!' && s[1] == '=') ||
                 (s[0] == '>' && s[1] == '=') || (s[0] == '<' && s[1] == '=')) {
            t->kind = T_OP;
            char op[3] = { s[0], s[1], 0 };
            token_set_text(t, op, 2);
            s += 2;
        } else if (strchr("+-*/%><", *s)) {
            t->kind = T_OP;
            token_set_text(t, s, 1);
            s++;
        } else {
            char buf[64];
            snprintf(buf, sizeof(buf), "unexpected character '%c'", *s);
            die(buf);
        }
        p->ntoks++;
    }
    Token *end = parser_next_slot(p);
    end->kind = T_END;
    token_set_text(end, "", 0);
    end->col = col_base + (int)(s - origin);
    p->ntoks++;
}

static Token *peek(Parser *p) {
    Token *t = &p->toks[p->pos];
    if (t->col > 0) cur_col = t->col;
    return t;
}
static Token *next_tok(Parser *p) {
    Token *t = &p->toks[p->pos];
    if (t->col > 0) cur_col = t->col;
    if (p->pos < p->ntoks - 1) p->pos++;
    return t;
}
static int peek_is(Parser *p, TokKind k, const char *text) {
    Token *t = peek(p);
    return t->kind == k && (!text || !strcmp(t->text, text));
}
static Token *peek_at(Parser *p, int offset) {
    int at = p->pos + offset;
    if (at >= p->ntoks) at = p->ntoks - 1;
    return &p->toks[at];
}
static int peek_at_is(Parser *p, int offset, const char *text) {
    Token *t = peek_at(p, offset);
    return t->kind == T_IDENT && !strcmp(t->text, text);
}
static int next_is_value_end(Parser *p) {
    Token *t = peek_at(p, 1);
    return t->kind == T_END || t->kind == T_OP || t->kind == T_RPAREN ||
           t->kind == T_COMMA || t->kind == T_COLON ||
           (t->kind == T_IDENT && (!strcmp(t->text, "then") ||
            !strcmp(t->text, "and") || !strcmp(t->text, "or") ||
            !strcmp(t->text, "times")));
}
static int starts_value(Parser *p) {
    Token *t = peek(p);
    if (t->kind == T_NUM || t->kind == T_STR || t->kind == T_LPAREN) return 1;
    if (t->kind == T_OP && (!strcmp(t->text, "-") || !strcmp(t->text, "+")))
        return 1;
    if (t->kind != T_IDENT) return 0;
    if (!strcmp(t->text, "then") || !strcmp(t->text, "and") ||
        !strcmp(t->text, "or") || !strcmp(t->text, "times") ||
        !strcmp(t->text, "to") || !strcmp(t->text, "with") ||
        !strcmp(t->text, "by") || !strcmp(t->text, "in") ||
        !strcmp(t->text, "from") || !strcmp(t->text, "exists"))
        return 0;
    return 1;
}
static void expect(Parser *p, TokKind k, const char *what) {
    if (peek(p)->kind != k) {
        char buf[128];
        snprintf(buf, sizeof(buf), "expected %s", what);
        die(buf);
    }
    next_tok(p);
}
static void expect_end(Parser *p) {
    if (peek(p)->kind != T_END) die("unexpected extra words at end of line");
}

/* ---- expression AST ----
 * The tokenizer produces tokens, the recursive-descent parser below
 * builds an Expr tree (AST) without evaluating anything, and eval_expr
 * walks that tree. Parsing a whole expression therefore has no side
 * effects: function calls and file reads only happen during evaluation,
 * after the syntax of the line has been accepted.
 *
 * or_expr        := and_expr ('or' and_expr)*
 * and_expr       := not_expr ('and' not_expr)*
 * not_expr       := 'not' not_expr | comparison
 * comparison     := additive (comp-op additive)*
 * additive       := multiplicative (('+'|'-') multiplicative)*
 * multiplicative := unary (('*'|'/'|'%') unary)*
 * unary          := '-' unary | primary
 * primary        := number | string | '(' expr ')' | ident | call
 * call           := name arg | name '(' arg (',' arg)* ')'
 *                   0-arg: name or name(); 1-arg: name arg or name(arg);
 *                   2+ args always need parentheses.
 */
typedef enum {
    E_NUM, E_STR, E_VAR, E_LIST, E_RECORD, E_NULL,
    E_CALL, E_BUILTIN, E_UNARY, E_BINARY
} ExprKind;

typedef struct Expr Expr;
struct Expr {
    ExprKind kind;
    double num;                 /* E_NUM */
    char *text;                 /* heap-owned E_STR contents; name/op for others */
    Expr *left;                 /* unary operand / binary left */
    Expr *right;                /* binary right */
    Expr **children;            /* list items, call args, builtin args */
    int nchildren;
    int capchildren;
    int col;                    /* 1-based source column */
};

static Expr *parse_expr(Parser *p);
static Expr *parse_additive(Parser *p);
static Expr *parse_unary(Parser *p);
static Expr *parse_not_expr(Parser *p);
static Expr *parse_call_arg(Parser *p);
static int starts_value(Parser *p);
static int starts_value_at_next(Parser *p);
static void exec_stmts(Stmt **stmts, int nstmts);

static Expr *new_expr(Parser *p, ExprKind kind, const char *text) {
    p->ast_nodes++;
    Expr *e = calloc(1, sizeof(Expr));
    if (!e) die("out of memory");
    e->kind = kind;
    e->col = cur_col > 0 ? cur_col : 1;
    if (text) {
        e->text = strdup(text);
        if (!e->text) die("out of memory");
    } else {
        e->text = strdup("");
        if (!e->text) die("out of memory");
    }
    return e;
}
static void expr_add_child(Expr *parent, Expr *child) {
    if (parent->nchildren == parent->capchildren) {
        int cap = parent->capchildren ? parent->capchildren * 2 : 4;
        Expr **children = realloc(parent->children, sizeof(Expr *) * cap);
        if (!children) die("out of memory");
        parent->children = children;
        parent->capchildren = cap;
    }
    parent->children[parent->nchildren++] = child;
}
static void free_expr(Expr *e) {
    if (!e) return;
    free_expr(e->left);
    free_expr(e->right);
    for (int i = 0; i < e->nchildren; i++) free_expr(e->children[i]);
    free(e->children);
    free(e->text);
    free(e);
}
static Expr *binary_expr(Parser *p, const char *op, Expr *left, Expr *right) {
    Expr *e = new_expr(p, E_BINARY, op);
    e->left = left;
    e->right = right;
    return e;
}
static Expr *builtin_expr(Parser *p, const char *name) {
    return new_expr(p, E_BUILTIN, name);
}
static double time_unit_seconds(const char *unit) {
    if (!strcmp(unit, "second") || !strcmp(unit, "seconds")) return 1;
    if (!strcmp(unit, "minute") || !strcmp(unit, "minutes")) return 60;
    if (!strcmp(unit, "hour") || !strcmp(unit, "hours")) return 3600;
    if (!strcmp(unit, "day") || !strcmp(unit, "days")) return 86400;
    if (!strcmp(unit, "week") || !strcmp(unit, "weeks")) return 604800;
    return 0;
}

static Value call_function(Func *f, Value *args, int nargs) {
    if (f->variadic ? nargs < f->arity - 1 : nargs != f->arity) {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 f->variadic
                     ? "function '%s' needs at least %d argument(s), got %d"
                     : "function '%s' needs %d argument(s), got %d",
                 f->name, f->variadic ? f->arity - 1 : f->arity, nargs);
        die(buf);
    }
    if (call_depth >= MAX_DEPTH) die("function calls nested too deeply");
    int saved_line = cur_line;
    int saved_col = cur_col;
    const char *saved_file = cur_file;
    int saved_scope = cur_scope;
    int saved_break = loop_break, saved_continue = loop_continue;
    push_call_frame(f->name);
    cur_scope = next_scope++;
    int fixed = f->variadic ? f->arity - 1 : nargs;
    for (int i = 0; i < fixed; i++) set_local_var(f->params[i], args[i]);
    if (f->variadic) {
        Value rest = make_list();
        for (int i = fixed; i < nargs; i++) list_push(v_list(rest), args[i]);
        set_local_var(f->params[fixed], rest);
        free_value(rest);
    }
    call_depth++;
    returning = 0;
    loop_break = 0; loop_continue = 0;
    exec_stmts(f->body, f->nbody);
    Value result = returning ? return_value : make_num(0);
    returning = 0;
    loop_break = saved_break; loop_continue = saved_continue;
    call_depth--;
    drop_scope_vars(cur_scope);
    cur_scope = saved_scope;
    cur_line = saved_line;
    cur_col = saved_col;
    cur_file = saved_file;
    pop_call_frame();
    return result;
}

static void expect_word(Parser *p, const char *word) {
    if (!peek_is(p, T_IDENT, word)) {
        char buf[128];
        snprintf(buf, sizeof(buf), "expected '%s'", word);
        die(buf);
    }
    next_tok(p);
}
static const char *need_text(Value *v, const char *what) {
    if (!(v_kind(*v) == VK_STR)) die(what);
    return v_str(*v);
}
static int need_index(Value *v, int n, const char *what) {
    if ((v_kind(*v) == VK_STR) || (v_kind(*v) == VK_LIST) || (v_kind(*v) == VK_RECORD) || (v_kind(*v) == VK_NULL) ||
        v_num(*v) != floor(v_num(*v)) ||
        v_num(*v) < 1 || v_num(*v) > n) {
        char buf[160];
        snprintf(buf, sizeof(buf), "%s index out of range (1 to %d)", what, n);
        die(buf);
    }
    return (int)v_num(*v) - 1;
}

/* ---- parser: tokens -> AST (no evaluation here) ---- */
static Expr *parse_primary(Parser *p) {
    Token *t = peek(p);
    if (t->kind == T_NUM) {
        Expr *e = new_expr(p, E_NUM, NULL);
        e->num = t->num;
        next_tok(p);
        return e;
    }
    if (t->kind == T_STR) {
        Expr *e = new_expr(p, E_STR, t->text);
        next_tok(p);
        return e;
    }
    if (t->kind == T_LPAREN) {
        next_tok(p);
        int saved_no_of = p->no_of;
        p->no_of = 0;
        Expr *e = parse_expr(p);
        p->no_of = saved_no_of;
        expect(p, T_RPAREN, "')'");
        return e;
    }
    if (t->kind != T_IDENT) die("expected a value");

    char name[MAX_NAME + 1];
    strcpy(name, t->text);
    if (!strcmp(name, "true") || !strcmp(name, "false")) {
        Expr *e = new_expr(p, E_NUM, NULL);
        e->num = !strcmp(name, "true");
        next_tok(p);
        return e;
    }
    if (!strcmp(name, "nothing")) {
        next_tok(p);
        return new_expr(p, E_NULL, NULL);
    }
    if (!strcmp(name, "empty") && (peek_at_is(p, 1, "list") || peek_at_is(p, 1, "record"))) {
        next_tok(p);
        if (peek_is(p, T_IDENT, "record")) {
            next_tok(p);
            return new_expr(p, E_RECORD, NULL);
        }
        expect_word(p, "list");
        return new_expr(p, E_LIST, NULL);
    }
    if (!strcmp(name, "record") && peek_at_is(p, 1, "with")) {
        /* record with name "lopan" and age 30
         * Keys are bare words or text; values are additive, so "and"
         * separates fields. Nest with parentheses:
         * record with address (record with city "Medan") and age 30 */
        next_tok(p);
        expect_word(p, "with");
        Expr *e = new_expr(p, E_RECORD, NULL);
        for (;;) {
            Token *key = peek(p);
            if (key->kind != T_IDENT && key->kind != T_STR)
                die("record with needs a field name");
            expr_add_child(e, new_expr(p, E_STR, key->text));
            next_tok(p);
            expr_add_child(e, parse_call_arg(p));
            if (peek_is(p, T_IDENT, "and")) { next_tok(p); continue; }
            break;
        }
        return e;
    }
    if (!strcmp(name, "parse") && peek_at_is(p, 1, "json")) {
        next_tok(p);
        expect_word(p, "json");
        Expr *e = builtin_expr(p, "parsejson");
        expr_add_child(e, parse_call_arg(p));
        return e;
    }
    if (!strcmp(name, "json") && peek_at_is(p, 1, "of") && !p->no_of) {
        next_tok(p);
        expect_word(p, "of");
        Expr *e = builtin_expr(p, "json");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "find") && !next_is_value_end(p)) {
        next_tok(p);
        int all = 0;
        if (peek_is(p, T_IDENT, "all")) { next_tok(p); all = 1; }
        Expr *e = builtin_expr(p, all ? "findall" : "find");
        expr_add_child(e, parse_unary(p));
        expect_word(p, "in");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "extract") && !next_is_value_end(p)) {
        next_tok(p);
        Expr *e = builtin_expr(p, "extract");
        expr_add_child(e, parse_unary(p));
        expect_word(p, "from");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "replace") && peek_at_is(p, 1, "matching")) {
        next_tok(p);
        next_tok(p);
        Expr *e = builtin_expr(p, "replacematching");
        expr_add_child(e, parse_unary(p));
        expect_word(p, "with");
        expr_add_child(e, parse_unary(p));
        expect_word(p, "in");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "field") && !next_is_value_end(p) && !peek_at_is(p, 1, "of")) {
        next_tok(p);
        Expr *e = builtin_expr(p, name);
        int saved_no_of = p->no_of;
        p->no_of = 1;
        expr_add_child(e, parse_call_arg(p));
        p->no_of = saved_no_of;
        expect_word(p, "of");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "list") && peek_at_is(p, 1, "of") && !p->no_of) {
        next_tok(p);
        expect_word(p, "of");
        Expr *e = new_expr(p, E_LIST, NULL);
        for (;;) {
            expr_add_child(e, parse_call_arg(p));
            if (peek_is(p, T_IDENT, "and")) { next_tok(p); continue; }
            break;
        }
        return e;
    }
    if ((!strcmp(name, "length") || !strcmp(name, "first") ||
        !strcmp(name, "last") || !strcmp(name, "uppercase") ||
        !strcmp(name, "lowercase") || !strcmp(name, "fields")) &&
        peek_at_is(p, 1, "of") && !p->no_of) {
        next_tok(p);
        expect_word(p, "of");
        Expr *e = builtin_expr(p, name);
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "item") && !next_is_value_end(p) && !peek_at_is(p, 1, "of")) {
        next_tok(p);
        Expr *e = builtin_expr(p, name);
        int saved_no_of = p->no_of;
        p->no_of = 1;
        expr_add_child(e, parse_call_arg(p));
        p->no_of = saved_no_of;
        expect_word(p, "of");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "byte") && !next_is_value_end(p) && !peek_at_is(p, 1, "of")) {
        next_tok(p);
        Expr *e = builtin_expr(p, name);
        int saved_no_of = p->no_of;
        p->no_of = 1;
        expr_add_child(e, parse_call_arg(p));
        p->no_of = saved_no_of;
        expect_word(p, "of");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "trim") && !next_is_value_end(p)) {
        next_tok(p);
        Expr *e = builtin_expr(p, name);
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "split") && !next_is_value_end(p)) {
        next_tok(p);
        Expr *e = builtin_expr(p, name);
        expr_add_child(e, parse_unary(p));
        expect_word(p, "by");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "join") && !next_is_value_end(p)) {
        next_tok(p);
        Expr *e = builtin_expr(p, name);
        expr_add_child(e, parse_unary(p));
        expect_word(p, "with");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "replace") && !next_is_value_end(p)) {
        next_tok(p);
        Expr *e = builtin_expr(p, name);
        expr_add_child(e, parse_unary(p));
        expect_word(p, "with");
        expr_add_child(e, parse_unary(p));
        expect_word(p, "in");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if ((!strcmp(name, "gpu_available") || !strcmp(name, "gpu_info") ||
         !strcmp(name, "gpu_add") || !strcmp(name, "gpu_mul") ||
         !strcmp(name, "gpu_multiply") || !strcmp(name, "gpu_dot") ||
         !strcmp(name, "gpu_sum") || !strcmp(name, "gpu_relu") ||
         !strcmp(name, "gpu_matmul")) &&
        peek_at(p, 1)->kind == T_LPAREN) {
        /* Call-style aliases for the gpu phrases below:
         * gpu_available() gpu_info() gpu_add(a, b) gpu_mul(a, b)
         * gpu_dot(a, b) gpu_sum(a) gpu_relu(a) gpu_matmul(a, b) */
        const char *builtin =
            !strcmp(name, "gpu_available") ? "gpuavailable" :
            !strcmp(name, "gpu_info") ? "gpuinfo" :
            !strcmp(name, "gpu_add") ? "gpuadd" :
            !strcmp(name, "gpu_dot") ? "gpudot" :
            !strcmp(name, "gpu_sum") ? "gpusum" :
            !strcmp(name, "gpu_relu") ? "gpurelu" :
            !strcmp(name, "gpu_matmul") ? "gpumatmul" : "gpumultiply";
        int arity = (!strcmp(name, "gpu_available") ||
                     !strcmp(name, "gpu_info")) ? 0 :
                    (!strcmp(name, "gpu_sum") ||
                     !strcmp(name, "gpu_relu")) ? 1 : 2;
        next_tok(p);
        expect(p, T_LPAREN, "'('");
        Expr *e = builtin_expr(p, builtin);
        if (peek(p)->kind != T_RPAREN) {
            for (;;) {
                expr_add_child(e, parse_expr(p));
                if (peek(p)->kind == T_COMMA) { next_tok(p); continue; }
                break;
            }
        }
        expect(p, T_RPAREN, "')'");
        if (e->nchildren != arity) {
            char buf[160];
            snprintf(buf, sizeof(buf), "%s needs %d argument(s), got %d",
                     name, arity, e->nchildren);
            die(buf);
        }
        return e;
    }
    if (!strcmp(name, "gpu") &&
        (peek_at_is(p, 1, "available") || peek_at_is(p, 1, "info") ||
         peek_at_is(p, 1, "add") || peek_at_is(p, 1, "multiply") ||
         peek_at_is(p, 1, "dot") || peek_at_is(p, 1, "sum") ||
         peek_at_is(p, 1, "relu") || peek_at_is(p, 1, "matmul"))) {
        /* gpu available / gpu info
         * gpu add a and b / gpu multiply a and b / gpu dot a and b
         * gpu sum a / gpu relu a / gpu matmul a and b
         * Lists are flat lists of numbers, except matmul, which takes
         * lists of row lists. Without a CUDA GPU the same phrases
         * compute on the CPU. */
        next_tok(p);
        char op[MAX_NAME + 1];
        strcpy(op, next_tok(p)->text);
        char builtin[MAX_NAME + 1];
        snprintf(builtin, sizeof(builtin), "gpu%s", op);
        Expr *e = builtin_expr(p, builtin);
        if (!strcmp(op, "available") || !strcmp(op, "info")) {
            return e;
        }
        if (!strcmp(op, "sum") || !strcmp(op, "relu")) {
            expr_add_child(e, parse_unary(p));
            return e;
        }
        expr_add_child(e, parse_call_arg(p));
        expect_word(p, "and");
        expr_add_child(e, parse_call_arg(p));
        return e;
    }
    if (!strcmp(name, "http") && (peek_at_is(p, 1, "get") || peek_at_is(p, 1, "post"))) {
        /* http get "http://127.0.0.1:8765/hello"
         * http get "http://..." with headers (record with Accept "application/json")
         * http get all urls
         * http post "http://..." with "hello"
         * http post json "http://..." with user
         * http post "http://..." with "hello" and headers (record with ...)
         * The result is a record: status, ok, body, headers (field names
         * lowercased). A non-2xx status is a normal result, not an error. */
        next_tok(p);
        int is_post;
        if (peek_is(p, T_IDENT, "get")) { next_tok(p); is_post = 0; }
        else if (peek_is(p, T_IDENT, "post")) { next_tok(p); is_post = 1; }
        else die("http needs get or post, like http get \"http://example.com\"");
        if (!is_post && peek_is(p, T_IDENT, "all")) {
            next_tok(p);
            Expr *e = builtin_expr(p, "httpgetall");
            expr_add_child(e, parse_unary(p));
            return e;
        }
        int json_body = 0;
        if (is_post && peek_is(p, T_IDENT, "json")) {
            next_tok(p);
            json_body = 1;
        }
        Expr *e = builtin_expr(p, !is_post ? "httpget"
                                  : json_body ? "httppostjson" : "httppost");
        expr_add_child(e, parse_unary(p)); /* url */
        if (is_post) {
            expect_word(p, "with");
            expr_add_child(e, parse_additive(p)); /* body */
            if (peek_is(p, T_IDENT, "and") && peek_at_is(p, 1, "headers")) {
                next_tok(p);
                next_tok(p);
                expr_add_child(e, parse_unary(p)); /* headers record */
            } else {
                expr_add_child(e, new_expr(p, E_NULL, NULL));
            }
        } else if (peek_is(p, T_IDENT, "with")) {
            next_tok(p);
            expect_word(p, "headers");
            expr_add_child(e, parse_unary(p)); /* headers record */
        } else {
            expr_add_child(e, new_expr(p, E_NULL, NULL));
        }
        return e;
    }
    if (!strcmp(name, "start") && peek_at_is(p, 1, "http") &&
        (peek_at_is(p, 2, "get"))) {
        next_tok(p);
        next_tok(p);
        next_tok(p);
        Expr *e = builtin_expr(p, "starthttpget");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "finish") && !next_is_value_end(p)) {
        next_tok(p);
        Expr *e = builtin_expr(p, "finish");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "read") && (peek_at_is(p, 1, "file") || peek_at_is(p, 1, "lines"))) {
        next_tok(p);
        int lines_mode = 0;
        if (peek_is(p, T_IDENT, "lines")) {
            next_tok(p);
            expect_word(p, "from");
            lines_mode = 1;
        }
        expect_word(p, "file");
        Expr *e = builtin_expr(p, lines_mode ? "readlines" : "read");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "file") && !next_is_value_end(p)) {
        next_tok(p);
        Expr *e = builtin_expr(p, "fileexists");
        expr_add_child(e, parse_unary(p));
        expect_word(p, "exists");
        return e;
    }
    if (!strcmp(name, "arguments") && next_is_value_end(p)) {
        next_tok(p);
        return builtin_expr(p, name);
    }
    if ((!strcmp(name, "now") || !strcmp(name, "today")) && next_is_value_end(p)) {
        next_tok(p);
        return builtin_expr(p, name);
    }
    if (!strcmp(name, "date") && !next_is_value_end(p)) {
        next_tok(p);
        if (peek_is(p, T_IDENT, "of")) {
            /* date of meeting: the "2026-12-28" text of a moment */
            next_tok(p);
            Expr *e = builtin_expr(p, "datetext");
            expr_add_child(e, parse_unary(p));
            return e;
        }
        Expr *e = builtin_expr(p, "date");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "moment") && !next_is_value_end(p)) {
        next_tok(p);
        if (peek_is(p, T_IDENT, "at")) {
            next_tok(p);
            expect_word(p, "timestamp");
            Expr *e = builtin_expr(p, "momenttimestamp");
            expr_add_child(e, parse_unary(p));
            return e;
        }
        Expr *e = builtin_expr(p, "moment");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "time") && peek_at_is(p, 1, "of") && !p->no_of) {
        next_tok(p);
        expect_word(p, "of");
        Expr *e = builtin_expr(p, "timetext");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if ((!strcmp(name, "year") || !strcmp(name, "month") ||
         !strcmp(name, "day") || !strcmp(name, "hour") ||
         !strcmp(name, "minute") || !strcmp(name, "second") ||
         !strcmp(name, "weekday") || !strcmp(name, "timestamp")) &&
        (peek_at_is(p, 1, "of") ||
         (!strcmp(name, "month") && peek_at_is(p, 1, "name")))) {
        next_tok(p);
        char builtin[MAX_NAME + 1];
        if (!strcmp(name, "month") && peek_is(p, T_IDENT, "name")) {
            next_tok(p);
            strcpy(builtin, "monthname");
        } else strcpy(builtin, name);
        expect_word(p, "of");
        Expr *e = builtin_expr(p, builtin);
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (time_unit_seconds(name) > 0 && peek_at_is(p, 1, "between")) {
        /* days between start and deadline */
        next_tok(p);
        expect_word(p, "between");
        Expr *e = builtin_expr(p, "between");
        expr_add_child(e, new_expr(p, E_STR, name));
        expr_add_child(e, parse_additive(p));
        expect_word(p, "and");
        expr_add_child(e, parse_additive(p));
        return e;
    }
    if (!strcmp(name, "number") && peek_at_is(p, 1, "of") && !p->no_of) {
        next_tok(p); expect_word(p, "of");
        Expr *e = builtin_expr(p, "numberof");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "text") && peek_at_is(p, 1, "of") && !p->no_of) {
        next_tok(p); expect_word(p, "of");
        Expr *e = builtin_expr(p, "textof");
        expr_add_child(e, parse_unary(p));
        return e;
    }
    if (!strcmp(name, "substring") && peek_at_is(p, 1, "of") && !p->no_of) {
        next_tok(p); expect_word(p, "of");
        Expr *e = builtin_expr(p, "substring");
        expr_add_child(e, parse_unary(p));
        expect_word(p, "from");
        expr_add_child(e, parse_additive(p));
        expect_word(p, "to");
        expr_add_child(e, parse_additive(p));
        return e;
    }
    Func *f = find_func(name);
    if (f) {
        next_tok(p); /* consume function name */
        Expr *e = new_expr(p, E_CALL, name);
        int needed = f->variadic ? f->arity - 1 : f->arity;
        if (peek(p)->kind == T_LPAREN) {
            next_tok(p);
            if (peek(p)->kind != T_RPAREN) {
                for (;;) {
                    if (e->nchildren >= 64) die("too many arguments");
                    expr_add_child(e, parse_expr(p));
                    if (peek(p)->kind == T_COMMA) { next_tok(p); continue; }
                    break;
                }
            }
            expect(p, T_RPAREN, "')'");
        } else if (needed >= 2 || (f->variadic && needed >= 1 && starts_value(p) &&
                   peek_at_is(p, 1, "and"))) {
            /* Two or more arguments always need parentheses, so the
             * function name and the argument list cannot be confused
             * with boolean `and`. Old sentence calls such as
             * `add 2 and 3` are a clear error, never a guess. */
            char buf[192];
            snprintf(buf, sizeof(buf),
                     "function '%s' needs parentheses for its arguments, "
                     "like %s(...)",
                     name, name);
            die(buf);
        } else if (needed == 1 || (f->variadic && needed == 0 && starts_value(p))) {
            expr_add_child(e, parse_call_arg(p));
            if (f->variadic && peek_is(p, T_IDENT, "and") &&
                peek_at(p, 1)->kind != T_END) {
                Token *after = peek_at(p, 1);
                int more = after->kind == T_NUM || after->kind == T_STR ||
                           after->kind == T_LPAREN || after->kind == T_IDENT ||
                           (after->kind == T_OP &&
                            (!strcmp(after->text, "-") || !strcmp(after->text, "+")));
                if (more) {
                    char buf[192];
                    snprintf(buf, sizeof(buf),
                             "function '%s' needs parentheses for several "
                             "arguments, like %s(...)",
                             name, name);
                    die(buf);
                }
            }
        } else if (needed > 0) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "function '%s' needs %d argument(s)", name, needed);
            die(buf);
        }
        if (!f->variadic && e->nchildren != f->arity) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "function '%s' needs %d argument(s), got %d",
                     name, f->arity, e->nchildren);
            die(buf);
        }
        if (f->variadic && e->nchildren < needed) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "function '%s' needs at least %d argument(s), got %d",
                     name, needed, e->nchildren);
            die(buf);
        }
        return e;
    }
    /* A plain variable. Unknown names are reported by the evaluator,
     * after the whole line has parsed. */
    next_tok(p);
    return new_expr(p, E_VAR, name);
}

static int starts_value_at_next(Parser *p) {
    Token *t = peek_at(p, 1);
    if (t->kind == T_NUM || t->kind == T_STR || t->kind == T_LPAREN) return 1;
    if (t->kind == T_OP && (!strcmp(t->text, "-") || !strcmp(t->text, "+")))
        return 1;
    if (t->kind != T_IDENT) return 0;
    if (!strcmp(t->text, "then") || !strcmp(t->text, "and") ||
        !strcmp(t->text, "or") || !strcmp(t->text, "times"))
        return 0;
    return 1;
}

static Expr *parse_call_arg(Parser *p) {
    if (peek_is(p, T_IDENT, "not") &&
        (starts_value_at_next(p) || peek_at_is(p, 1, "not"))) {
        next_tok(p);
        Expr *e = new_expr(p, E_UNARY, "not");
        e->left = parse_call_arg(p);
        return e;
    }
    return parse_additive(p);
}

static Expr *parse_unary(Parser *p) {
    if (++p->parse_depth > MAX_PARSE_DEPTH) die("expression nested too deeply");
    Expr *e;
    if (peek_is(p, T_OP, "-") || peek_is(p, T_OP, "+")) {
        char op[MAX_NAME + 1];
        strcpy(op, next_tok(p)->text);
        e = new_expr(p, E_UNARY, op);
        e->left = parse_unary(p);
    } else {
        e = parse_primary(p);
        /* A duration: 7 days, 2 hours. It is a plain number of seconds,
         * so start + 7 days moves a moment and 2 hours is 7200. */
        if (peek(p)->kind == T_IDENT &&
            time_unit_seconds(peek(p)->text) > 0) {
            double factor = time_unit_seconds(next_tok(p)->text);
            Expr *amount = new_expr(p, E_NUM, NULL);
            amount->num = factor;
            e = binary_expr(p, "*", e, amount);
        }
    }
    p->parse_depth--;
    return e;
}

static Expr *parse_multiplicative(Parser *p) {
    Expr *e = parse_unary(p);
    while (peek(p)->kind == T_OP &&
           (!strcmp(peek(p)->text, "*") || !strcmp(peek(p)->text, "/") ||
            !strcmp(peek(p)->text, "%"))) {
        char op[3];
        strcpy(op, next_tok(p)->text);
        e = binary_expr(p, op, e, parse_unary(p));
    }
    return e;
}
static Expr *parse_additive(Parser *p) {
    Expr *e = parse_multiplicative(p);
    while (peek(p)->kind == T_OP &&
           (!strcmp(peek(p)->text, "+") || !strcmp(peek(p)->text, "-"))) {
        char op[3];
        strcpy(op, next_tok(p)->text);
        e = binary_expr(p, op, e, parse_multiplicative(p));
    }
    return e;
}
static Expr *parse_comparison(Parser *p) {
    Expr *e = parse_additive(p);
    for (;;) {
        if (peek(p)->kind == T_OP &&
            (!strcmp(peek(p)->text, "==") || !strcmp(peek(p)->text, "!=") ||
             !strcmp(peek(p)->text, ">=") || !strcmp(peek(p)->text, "<=") ||
             !strcmp(peek(p)->text, ">") || !strcmp(peek(p)->text, "<"))) {
            char op[3];
            strcpy(op, next_tok(p)->text);
            e = binary_expr(p, op, e, parse_additive(p));
            continue;
        }
        if (peek_is(p, T_IDENT, "contains")) {
            next_tok(p);
            e = binary_expr(p, "contains", e, parse_additive(p));
            continue;
        }
        if (peek_is(p, T_IDENT, "matches")) {
            next_tok(p);
            e = binary_expr(p, "matches", e, parse_additive(p));
            continue;
        }
        if (peek_is(p, T_IDENT, "starts") || peek_is(p, T_IDENT, "ends")) {
            int starts = peek_is(p, T_IDENT, "starts");
            next_tok(p);
            expect_word(p, "with");
            e = binary_expr(p, starts ? "starts" : "ends", e,
                            parse_additive(p));
            continue;
        }
        break;
    }
    return e;
}

/* Conventional precedence: or loosest, then and, then not, then
 * comparison. Comparisons bind tighter than not, so `not 1 == 0`
 * means `not (1 == 0)`. Both and/or short-circuit. A call with two
 * or more arguments uses parentheses, so `and` in a condition is
 * never an argument separator. */
static Expr *parse_not_expr(Parser *p) {
    if (peek_is(p, T_IDENT, "not") &&
        (starts_value_at_next(p) || peek_at_is(p, 1, "not"))) {
        next_tok(p);
        Expr *e = new_expr(p, E_UNARY, "not");
        e->left = parse_not_expr(p);
        return e;
    }
    return parse_comparison(p);
}
static Expr *parse_and_expr(Parser *p) {
    Expr *e = parse_not_expr(p);
    while (peek_is(p, T_IDENT, "and")) {
        next_tok(p);
        e = binary_expr(p, "and", e, parse_not_expr(p));
    }
    return e;
}
static Expr *parse_expr(Parser *p) {
    int saw_and = 0, saw_or = 0;
    Expr *e = parse_and_expr(p);
    if (e->kind == E_BINARY && !strcmp(e->text, "and")) saw_and = 1;
    while (peek_is(p, T_IDENT, "or")) {
        saw_or = 1;
        next_tok(p);
        Expr *rhs = parse_and_expr(p);
        if (rhs->kind == E_BINARY && !strcmp(rhs->text, "and")) saw_and = 1;
        e = binary_expr(p, "or", e, rhs);
    }
    if (saw_and && saw_or && upi_check_mode) {
        fprintf(stderr,
                "warning line %d column %d: mixed 'and'/'or' without "
                "parentheses\n",
                cur_line, cur_col > 0 ? cur_col : 1);
    }
    return e;
}

/* ---- evaluator: walk the AST ---- */
static Value apply_op(const char *op, Value a, Value b) {
    if (!strcmp(op, "and")) return make_num(truthy(&a) && truthy(&b));
    if (!strcmp(op, "or")) return make_num(truthy(&a) || truthy(&b));
    if (!strcmp(op, "+")) {
        if ((v_kind(a) == VK_LIST) && (v_kind(b) == VK_LIST)) {
            Value out = make_list();
            for (int i = 0; i < v_list(a)->n; i++) list_push(v_list(out), v_list(a)->items[i]);
            for (int i = 0; i < v_list(b)->n; i++) list_push(v_list(out), v_list(b)->items[i]);
            return out;
        }
        if ((v_kind(a) == VK_RECORD) && (v_kind(b) == VK_RECORD)) {
            Value out = clone_value(a);
            ensure_unique(&out);
            for (int i = 0; i < v_rec(b)->n; i++)
                record_set(v_rec(out), v_rec(b)->keys[i], v_rec(b)->items[i]);
            return out;
        }
        if ((v_kind(a) == VK_TIME) && (v_kind(b) == VK_TIME))
            die("cannot add two dates/times; subtract them or add a duration like 7 days");
        if (((v_kind(a) == VK_TIME) || (v_kind(b) == VK_TIME)) && !(v_kind(a) == VK_STR) && !(v_kind(b) == VK_STR)) {
            Value moment = (v_kind(a) == VK_TIME) ? a : b;
            Value amount = (v_kind(a) == VK_TIME) ? b : a;
            if ((v_kind(amount) == VK_LIST) || (v_kind(amount) == VK_RECORD) || (v_kind(amount) == VK_NULL))
                die("adding to a date/time needs a duration like 7 days");
            return make_time(v_num(moment) + v_num(amount));
        }
        if (((v_kind(a) == VK_LIST) || (v_kind(b) == VK_LIST) || (v_kind(a) == VK_RECORD) || (v_kind(b) == VK_RECORD)) &&
            !(v_kind(a) == VK_STR) && !(v_kind(b) == VK_STR))
            die("cannot add a single value to a list or record");
        if ((v_kind(a) == VK_STR) || (v_kind(b) == VK_STR)) {
            char *sa = value_to_text(&a);
            char *sb = value_to_text(&b);
            size_t la = strlen(sa), lb = strlen(sb);
            if (la > SIZE_MAX - lb - 1) {
                free(sa); free(sb);
                die("out of memory");
            }
            char *out = malloc(la + lb + 1);
            if (!out) die("out of memory");
            memcpy(out, sa, la);
            memcpy(out + la, sb, lb + 1);
            free(sa); free(sb);
            Value result = make_str(out);
            free(out);
            return result;
        }
        return make_num(checked_arith(v_num(a) + v_num(b), v_num(a), v_num(b)));
    }
    if (!strcmp(op, "==") || !strcmp(op, "!=")) {
        int eq = values_equal(a, b);
        return make_num(!strcmp(op, "==") ? eq : !eq);
    }
    if (!strcmp(op, ">") || !strcmp(op, "<") ||
        !strcmp(op, ">=") || !strcmp(op, "<=")) {
        int cmp;
        if ((v_kind(a) == VK_TIME) || (v_kind(b) == VK_TIME)) {
            if (!(v_kind(a) == VK_TIME) || !(v_kind(b) == VK_TIME))
                die("cannot compare a date/time with another kind of value");
            cmp = (v_num(a) > v_num(b)) - (v_num(a) < v_num(b));
        } else if ((v_kind(a) == VK_LIST) || (v_kind(b) == VK_LIST) || (v_kind(a) == VK_RECORD) || (v_kind(b) == VK_RECORD) ||
            (v_kind(a) == VK_NULL) || (v_kind(b) == VK_NULL))
            die("cannot order lists, records, or nothing with > or <");
        else if ((v_kind(a) == VK_STR) && (v_kind(b) == VK_STR)) cmp = strcmp(v_str(a), v_str(b));
        else if (!(v_kind(a) == VK_STR) && !(v_kind(b) == VK_STR))
            cmp = (v_num(a) > v_num(b)) - (v_num(a) < v_num(b));
        else die("cannot compare text with a number");
        if (!strcmp(op, ">")) return make_num(cmp > 0);
        if (!strcmp(op, "<")) return make_num(cmp < 0);
        if (!strcmp(op, ">=")) return make_num(cmp >= 0);
        return make_num(cmp <= 0);
    }
    if (!strcmp(op, "-") && ((v_kind(a) == VK_TIME) || (v_kind(b) == VK_TIME))) {
        if ((v_kind(a) == VK_TIME) && (v_kind(b) == VK_TIME)) return make_num(v_num(a) - v_num(b));
        if ((v_kind(a) == VK_TIME) && !(v_kind(b) == VK_STR) && !(v_kind(b) == VK_LIST) && !(v_kind(b) == VK_RECORD) && !(v_kind(b) == VK_NULL))
            return make_time(v_num(a) - v_num(b));
        die("subtracting from a date/time needs a duration like 7 days");
    }
    if ((v_kind(a) == VK_TIME) || (v_kind(b) == VK_TIME))
        die("date/time arithmetic is adding or subtracting a duration, or subtracting two dates/times");
    if ((v_kind(a) == VK_STR) || (v_kind(b) == VK_STR) || (v_kind(a) == VK_LIST) || (v_kind(b) == VK_LIST) ||
        (v_kind(a) == VK_RECORD) || (v_kind(b) == VK_RECORD) || (v_kind(a) == VK_NULL) || (v_kind(b) == VK_NULL))
        die("arithmetic needs numbers");
    if (!strcmp(op, "-")) return make_num(checked_arith(v_num(a) - v_num(b), v_num(a), v_num(b)));
    if (!strcmp(op, "*")) return make_num(checked_arith(v_num(a) * v_num(b), v_num(a), v_num(b)));
    if (!strcmp(op, "/")) {
        if (v_num(b) == 0) die("division by zero");
        return make_num(checked_arith(v_num(a) / v_num(b), v_num(a), v_num(b)));
    }
    if (!strcmp(op, "%")) {
        if (v_num(b) == 0) die("division by zero");
        return make_num(checked_arith(fmod(v_num(a), v_num(b)), v_num(a), v_num(b)));
    }
    die("unknown operator");
    return make_num(0);
}

static Value eval_expr(Expr *e);
/* Builtins live in their own function so their text buffers are not part
 * of every recursive eval_expr stack frame. */
static int date_digits(const char *text, int at, int count) {
    int value = 0;
    for (int i = 0; i < count; i++) {
        if (!isdigit((unsigned char)text[at + i])) return -1;
        value = value * 10 + (text[at + i] - '0');
    }
    return value;
}
/* Strict "2026-12-28" for date, plus " 20:55", " 20:55:18", "T...Z"
 * for moment. A real calendar date is required: 2026-02-30 is an
 * error, never silently rolled into March. */
static Value parse_date_text(const char *text, int with_time) {
    size_t len = strlen(text);
    int year = len >= 10 ? date_digits(text, 0, 4) : -1;
    int month = len >= 10 ? date_digits(text, 5, 2) : -1;
    int day = len >= 10 ? date_digits(text, 8, 2) : -1;
    if (len < 10 || year < 1 || text[4] != '-' || text[7] != '-' ||
        month < 1 || month > 12 || day < 1 || day > days_in_month(year, month))
        die(with_time ? "invalid moment, write it like \"2026-12-28 20:55:18\""
                      : "invalid date, write it like \"2026-12-28\"");
    long long seconds = days_from_civil(year, month, day) * 86400;
    if (!with_time) {
        if (len != 10) die("invalid date, write it like \"2026-12-28\"");
        return make_time((double)seconds);
    }
    if (len == 10) return make_time((double)seconds);
    const char *rest = text + 10;
    size_t rlen = len - 10;
    if (rlen > 0 && rest[rlen - 1] == 'Z') rlen--;
    if ((rest[0] != ' ' && rest[0] != 'T') ||
        (rlen != 6 && rlen != 9) || rest[3] != ':' ||
        (rlen == 9 && rest[6] != ':'))
        die("invalid moment, write it like \"2026-12-28 20:55:18\"");
    int hour = date_digits(rest, 1, 2);
    int minute = date_digits(rest, 4, 2);
    int second = rlen == 9 ? date_digits(rest, 7, 2) : 0;
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 59)
        die("invalid moment, write it like \"2026-12-28 20:55:18\"");
    return make_time((double)(seconds + hour * 3600 + minute * 60 + second));
}
static Value need_time(Value *v, const char *what) {
    if (!(v_kind(*v) == VK_TIME)) die(what);
    return *v;
}
#ifndef UPI_NO_NETWORK
/* ---- HTTP/HTTPS client (native only) ----
 * http get/post over http:// using POSIX sockets, and over https://
 * when built with TLS support (-DUPI_WITH_TLS, OpenSSL; plain `make`
 * does this, `make TLS=0` builds http-only). HTTPS always verifies
 * the server certificate against the system CA store (or the PEM file
 * named by the UPI_CA_FILE environment variable, for a private CA)
 * and checks that the certificate matches the host name; a bad,
 * expired, untrusted, or wrong-host certificate is a clear error.
 * There is no insecure mode and no silent downgrade: a build without
 * TLS rejects https:// URLs, and a redirect from https:// down to
 * http:// is refused. A non-2xx status is a normal result record
 * (status, ok, body, headers with lowercased field names), so programs
 * can handle 404 themselves. Redirects are followed up to a limit.
 * The body must fit an Upi string (262144 characters); a longer body is
 * a clear error, never silent truncation. */
typedef struct {
    char host[512];
    char host_header[600];
    int port;
    int tls; /* 1 for https://, 0 for http:// */
    char path[MAX_URL + 1];
} HttpUrl;

static int http_default_port(const HttpUrl *url) {
    return url->tls ? 443 : 80;
}

static void parse_http_url(const char *url, HttpUrl *out) {
    size_t scheme_len;
    if (!strncasecmp(url, "https://", 8)) {
        out->tls = 1;
        scheme_len = 8;
    } else if (!strncasecmp(url, "http://", 7)) {
        out->tls = 0;
        scheme_len = 7;
    } else {
        die("invalid http url, write it like \"https://example.com/hello\"");
        return;
    }
    for (const unsigned char *p = (const unsigned char *)url; *p; p++)
        if (*p <= ' ' || *p == 0x7f)
            die("invalid http url (spaces and control characters are not allowed)");
    const char *rest = url + scheme_len;
    const char *slash = strchr(rest, '/');
    const char *query = strchr(rest, '?');
    const char *frag = strchr(rest, '#');
    const char *auth_end = rest + strlen(rest);
    if (slash && slash < auth_end) auth_end = slash;
    if (query && query < auth_end) auth_end = query;
    if (frag && frag < auth_end) auth_end = frag;
    size_t auth_len = (size_t)(auth_end - rest);
    if (auth_len == 0 || auth_len >= sizeof(out->host_header))
        die("invalid http url (missing or overlong host)");
    char authority[600];
    memcpy(authority, rest, auth_len);
    authority[auth_len] = 0;
    if (strchr(authority, '@'))
        die("http urls with a user name and password are not supported");
    out->port = http_default_port(out);
    const char *port_text = NULL;
    if (authority[0] == '[') {
        char *close = strchr(authority, ']');
        if (!close || close == authority + 1)
            die("invalid http url (bad IPv6 host)");
        size_t host_len = (size_t)(close - authority - 1);
        if (host_len >= sizeof(out->host)) die("invalid http url (host too long)");
        memcpy(out->host, authority + 1, host_len);
        out->host[host_len] = 0;
        if (close[1] == ':') port_text = close + 2;
        else if (close[1] != 0) die("invalid http url (bad IPv6 host)");
        snprintf(out->host_header, sizeof(out->host_header), "[%s]", out->host);
    } else {
        char *colon = strrchr(authority, ':');
        if (colon) {
            *colon = 0;
            port_text = colon + 1;
        }
        if (!authority[0] || strlen(authority) >= sizeof(out->host))
            die("invalid http url (missing or overlong host)");
        strcpy(out->host, authority);
        strcpy(out->host_header, authority);
    }
    for (const unsigned char *p = (const unsigned char *)out->host; *p; p++)
        if (!isalnum(*p) && !strchr("-._:", *p))
            die("invalid http url (bad host name)");
    if (port_text) {
        if (!port_text[0]) die("invalid http url (missing port)");
        long port = 0;
        for (const char *p = port_text; *p; p++) {
            if (!isdigit((unsigned char)*p)) die("invalid http url (bad port)");
            port = port * 10 + (*p - '0');
            if (port > 65535) die("invalid http url (port out of range)");
        }
        if (port < 1) die("invalid http url (port out of range)");
        out->port = (int)port;
    }
    const char *path = auth_end;
    if (path[0] == 0 || path[0] == '#') {
        strcpy(out->path, "/");
    } else if (path[0] == '?') {
        if (strlen(path) + 1 > MAX_URL) die("http url too long");
        out->path[0] = '/';
        strcpy(out->path + 1, path);
    } else {
        if (strlen(path) > MAX_URL) die("http url too long");
        strcpy(out->path, path);
    }
    char *hash = strchr(out->path, '#');
    if (hash) *hash = 0; /* fragments are never sent to the server */
    if (!out->path[0]) strcpy(out->path, "/");
#ifndef UPI_WITH_TLS
    if (out->tls)
        die("https is not supported in this build (built without TLS); "
            "rebuild with TLS support (make, or gcc -DUPI_WITH_TLS "
            "native/upi.c -lssl -lcrypto) -- https urls are never "
            "downgraded to http");
#endif
}

static void resolve_http_redirect(const HttpUrl *current, const char *location,
                                  char *out, size_t cap) {
    const char *scheme = current->tls ? "https" : "http";
    char base[1024];
    if (current->port == http_default_port(current))
        snprintf(base, sizeof(base), "%s://%s", scheme, current->host_header);
    else
        snprintf(base, sizeof(base), "%s://%s:%d",
                 scheme, current->host_header, current->port);
    int written;
    if (!strncasecmp(location, "http://", 7) ||
        !strncasecmp(location, "https://", 8)) {
        written = snprintf(out, cap, "%s", location);
    } else if (!strncmp(location, "//", 2)) {
        /* Scheme-relative redirect keeps the current scheme, so an
         * https page never drops to http through a //host redirect. */
        written = snprintf(out, cap, "%s:%s", scheme, location);
    } else if (location[0] == '/') {
        written = snprintf(out, cap, "%s%s", base, location);
    } else if (location[0] == '?' || location[0] == '#' || location[0] == 0) {
        char path[MAX_URL + 1];
        strcpy(path, current->path);
        char *q = strchr(path, '?');
        if (q) *q = 0;
        written = snprintf(out, cap, "%s%s%s", base, path, location);
    } else {
        char path[MAX_URL + 1];
        strcpy(path, current->path);
        char *q = strchr(path, '?');
        if (q) *q = 0;
        char *last = strrchr(path, '/');
        if (last) last[1] = 0;
        else strcpy(path, "/");
        written = snprintf(out, cap, "%s%s%s", base, path, location);
    }
    if (written < 0 || (size_t)written >= cap) die("http redirect url too long");
}

static int http_header_name_ok(const char *name) {
    if (!name[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (!isalnum(*p) && !strchr("!#$%&'*+-.^_`|~", *p)) return 0;
    return 1;
}
static int http_name_is(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}
/* Build the caller's header lines. Returns 1 if they set Content-Type. */
static int http_custom_headers(StrBuf *out, Value headers) {
    if (v_kind(headers) == VK_NULL) return 0;
    if (v_kind(headers) != VK_RECORD)
        die("http headers needs a record, like headers (record with Accept \"application/json\")");
    int has_content_type = 0;
    for (int i = 0; i < v_rec(headers)->n; i++) {
        const char *name = v_rec(headers)->keys[i];
        Value v = v_rec(headers)->items[i];
        if (!http_header_name_ok(name)) dief("bad http header name:", name);
        if (http_name_is(name, "host") || http_name_is(name, "content-length") ||
            http_name_is(name, "connection") || http_name_is(name, "accept-encoding")) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "http header '%s' is set by Upi and cannot be set by hand", name);
            die(buf);
        }
        char num_text[64];
        const char *value;
        if (v_kind(v) == VK_STR) value = v_str(v);
        else if (v_kind(v) == VK_NUM) {
            char *text = value_to_text(&v);
            snprintf(num_text, sizeof(num_text), "%s", text);
            free(text);
            value = num_text;
        } else die("http header values need text or a number");
        if (strlen(value) > MAX_HEADER_VALUE)
            die("http header value too long");
        if (strchr(value, '\r') || strchr(value, '\n'))
            die("http header values cannot contain line breaks");
        if (http_name_is(name, "content-type")) has_content_type = 1;
        sb_puts(out, name);
        sb_puts(out, ": ");
        sb_puts(out, value);
        sb_puts(out, "\r\n");
    }
    return has_content_type;
}

static int http_connect(const HttpUrl *url) {
    char port_text[16];
    snprintf(port_text, sizeof(port_text), "%d", url->port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    struct addrinfo *addrs = NULL;
    int gai = getaddrinfo(url->host, port_text, &hints, &addrs);
    if (gai != 0) {
        char buf[768];
        snprintf(buf, sizeof(buf), "cannot find http host '%s': %s",
                 url->host, gai_strerror(gai));
        die(buf);
    }
    int last_error = ECONNREFUSED;
    for (struct addrinfo *ai = addrs; ai; ai = ai->ai_next) {
        int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { last_error = errno; continue; }
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int ok = 0;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            ok = 1;
        } else if (errno == EINPROGRESS) {
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(fd, &writable);
            struct timeval tv = { HTTP_TIMEOUT_SECONDS, 0 };
            int ready = select(fd + 1, NULL, &writable, NULL, &tv);
            if (ready > 0) {
                int err = 0;
                socklen_t err_len = sizeof(err);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) == 0 &&
                    err == 0)
                    ok = 1;
                else last_error = err ? err : errno;
            } else if (ready == 0) {
                last_error = ETIMEDOUT;
            } else {
                last_error = errno;
            }
        } else {
            last_error = errno;
        }
        if (!ok) { close(fd); continue; }
        if (flags >= 0) fcntl(fd, F_SETFL, flags);
        struct timeval tv = { HTTP_TIMEOUT_SECONDS, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        freeaddrinfo(addrs);
        return fd;
    }
    freeaddrinfo(addrs);
    char buf[768];
    snprintf(buf, sizeof(buf), "cannot connect to %s:%d: %s",
             url->host, url->port, strerror(last_error));
    die(buf);
    return -1;
}

/* One open connection: a plain socket, plus an OpenSSL session when
 * the URL is https:// in a TLS build. */
typedef struct {
    int fd;
    int tls;
#ifdef UPI_WITH_TLS
    SSL *ssl;
#endif
} HttpConn;

#ifdef UPI_WITH_TLS
/* Start TLS on an already-connected socket. Certificate verification
 * is always on: the chain must verify against the system CA store
 * (or the PEM file in UPI_CA_FILE, for a private CA) and the
 * certificate must match the host name (or IP address) in the URL.
 * Any failure is a clear error; there is no insecure fallback. */
static SSL *https_start_tls(int fd, const HttpUrl *url) {
    signal(SIGPIPE, SIG_IGN);
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) die("https failed: cannot create a TLS context");
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    const char *ca_file = getenv("UPI_CA_FILE");
    if (ca_file && ca_file[0]) {
        if (SSL_CTX_load_verify_locations(ctx, ca_file, NULL) != 1) {
            char buf[768];
            snprintf(buf, sizeof(buf),
                     "https failed: cannot load CA certificates from "
                     "UPI_CA_FILE '%s'", ca_file);
            SSL_CTX_free(ctx);
            close(fd);
            die(buf);
        }
    } else {
        /* Default OpenSSL paths, plus well-known system CA bundles.
         * A statically linked release binary often has a compiled-in
         * OPENSSLDIR that does not exist on the machine that runs it
         * (Homebrew's prefix on macOS is the usual case). Loading the
         * host bundle keeps HTTPS working out of the box. */
        int loaded = SSL_CTX_set_default_verify_paths(ctx) == 1;
        static const char *bundles[] = {
            "/etc/ssl/certs/ca-certificates.crt", /* Debian/Ubuntu */
            "/etc/pki/tls/certs/ca-bundle.crt",   /* Fedora/RHEL */
            "/etc/ssl/cert.pem",                  /* macOS, Alpine */
            "/etc/ssl/ca-bundle.pem",             /* openSUSE */
            "/usr/local/share/certs/ca-root-nss.crt",
            "/usr/local/etc/openssl@3/cert.pem",
            "/usr/local/etc/openssl/cert.pem",
            "/opt/homebrew/etc/openssl@3/cert.pem",
            "/opt/homebrew/etc/openssl/cert.pem",
            NULL
        };
        for (int i = 0; bundles[i]; i++) {
            if (access(bundles[i], R_OK) == 0 &&
                SSL_CTX_load_verify_locations(ctx, bundles[i], NULL) == 1)
                loaded = 1;
        }
        if (!loaded) {
            SSL_CTX_free(ctx);
            close(fd);
            die("https failed: cannot load the system CA certificates; "
                "set UPI_CA_FILE to a CA bundle file");
        }
    }
    SSL *ssl = SSL_new(ctx);
    SSL_CTX_free(ctx);
    if (!ssl) {
        close(fd);
        die("https failed: cannot create a TLS session");
    }
    unsigned char ip[16];
    int is_ip = inet_pton(AF_INET, url->host, ip) == 1 ||
                inet_pton(AF_INET6, url->host, ip) == 1;
    if (!is_ip)
        SSL_set_tlsext_host_name(ssl, url->host); /* SNI */
    X509_VERIFY_PARAM *param = SSL_get0_param(ssl);
    if (is_ip) X509_VERIFY_PARAM_set1_ip_asc(param, url->host);
    else X509_VERIFY_PARAM_set1_host(param, url->host, 0);
    X509_VERIFY_PARAM_set_hostflags(param,
                                    X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    static const unsigned char alpn[] = {8, 'h', 't', 't', 'p', '/', '1', '.', '1'};
    SSL_set_alpn_protos(ssl, alpn, sizeof(alpn));
    SSL_set_fd(ssl, fd);
    if (SSL_connect(ssl) != 1) {
        long verify = SSL_get_verify_result(ssl);
        char buf[900];
        if (verify != X509_V_OK) {
            snprintf(buf, sizeof(buf),
                     "https certificate verification failed for host "
                     "'%s': %s", url->host,
                     X509_verify_cert_error_string(verify));
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            snprintf(buf, sizeof(buf), "https request timed out");
        } else {
            unsigned long err = ERR_get_error();
            const char *reason = err ? ERR_reason_error_string(err) : NULL;
            snprintf(buf, sizeof(buf),
                     "https handshake failed for host '%s': %s",
                     url->host,
                     reason ? reason : "the server did not speak TLS");
        }
        SSL_free(ssl);
        close(fd);
        die(buf);
    }
    long verify = SSL_get_verify_result(ssl);
    X509 *peer = SSL_get1_peer_certificate(ssl);
    if (verify != X509_V_OK || !peer) {
        char buf[900];
        snprintf(buf, sizeof(buf),
                 "https certificate verification failed for host '%s': %s",
                 url->host,
                 peer ? X509_verify_cert_error_string(verify)
                      : "the server sent no certificate");
        if (peer) X509_free(peer);
        SSL_free(ssl);
        close(fd);
        die(buf);
    }
    X509_free(peer);
    return ssl;
}
#endif /* UPI_WITH_TLS */

static HttpConn http_open(const HttpUrl *url) {
    HttpConn conn;
    memset(&conn, 0, sizeof(conn));
    conn.fd = http_connect(url);
    conn.tls = url->tls;
#ifdef UPI_WITH_TLS
    if (url->tls) conn.ssl = https_start_tls(conn.fd, url);
#endif
    return conn;
}

static void http_close(HttpConn *conn) {
#ifdef UPI_WITH_TLS
    if (conn->ssl) {
        /* The full response is already read (or the request failed);
         * do not wait for the peer's close_notify. */
        SSL_set_quiet_shutdown(conn->ssl, 1);
        SSL_free(conn->ssl);
        conn->ssl = NULL;
    }
#endif
    close(conn->fd);
}

static void http_send_all(HttpConn *conn, const char *data, size_t len) {
    const char *scheme = conn->tls ? "https" : "http";
    size_t sent = 0;
    while (sent < len) {
        ssize_t n;
#ifdef UPI_WITH_TLS
        if (conn->ssl) {
            int written = SSL_write(conn->ssl, data + sent,
                                    (int)(len - sent));
            if (written <= 0) {
                int ssl_err = SSL_get_error(conn->ssl, written);
                if (ssl_err == SSL_ERROR_WANT_READ ||
                    ssl_err == SSL_ERROR_WANT_WRITE)
                    continue;
                char buf[256];
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    snprintf(buf, sizeof(buf), "%s request timed out", scheme);
                else
                    snprintf(buf, sizeof(buf),
                             "could not send %s request (TLS error)", scheme);
                die(buf);
            }
            n = written;
        } else
#endif
        {
#ifdef MSG_NOSIGNAL
            n = send(conn->fd, data + sent, len - sent, MSG_NOSIGNAL);
#else
            n = send(conn->fd, data + sent, len - sent, 0);
#endif
            if (n < 0) {
                if (errno == EINTR) continue;
                char buf[256];
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    snprintf(buf, sizeof(buf), "%s request timed out", scheme);
                else
                    snprintf(buf, sizeof(buf),
                             "could not send %s request: %s",
                             scheme, strerror(errno));
                die(buf);
            }
            if (n == 0) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "could not send %s request (connection closed)",
                         scheme);
                die(buf);
            }
        }
        sent += (size_t)n;
    }
}

/* Read some response bytes: >0 bytes read, 0 on a clean end of the
 * response stream. Errors and timeouts are clear errors. For TLS an
 * abrupt close without close_notify is an error, not a clean end, so
 * a truncated https response can never pass as complete. */
static ssize_t http_recv_some(HttpConn *conn, char *buf, size_t cap) {
    const char *scheme = conn->tls ? "https" : "http";
#ifdef UPI_WITH_TLS
    if (conn->ssl) {
        for (;;) {
            int n = SSL_read(conn->ssl, buf, (int)cap);
            if (n > 0) return n;
            int ssl_err = SSL_get_error(conn->ssl, n);
            if (ssl_err == SSL_ERROR_WANT_READ ||
                ssl_err == SSL_ERROR_WANT_WRITE)
                continue;
            if (ssl_err == SSL_ERROR_ZERO_RETURN) return 0;
            char msg[256];
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                snprintf(msg, sizeof(msg), "%s request timed out", scheme);
            else if (ssl_err == SSL_ERROR_SYSCALL && errno == 0)
                snprintf(msg, sizeof(msg),
                         "https connection closed early "
                         "(no TLS close_notify; response may be truncated)");
            else
                snprintf(msg, sizeof(msg),
                         "could not read %s response (TLS error)", scheme);
            die(msg);
            return -1;
        }
    }
#endif
    for (;;) {
        ssize_t n = recv(conn->fd, buf, cap, 0);
        if (n >= 0) return n;
        if (errno == EINTR) continue;
        char msg[256];
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            snprintf(msg, sizeof(msg), "%s request timed out", scheme);
        else
            snprintf(msg, sizeof(msg), "could not read %s response: %s",
                     scheme, strerror(errno));
        die(msg);
        return -1;
    }
}

/* Where the header block ends, or -1. Sets body_at past the blank line. */
static long http_header_end(const char *buf, size_t len, size_t *body_at) {
    for (size_t i = 0; i + 3 < len; i++) {
        if (!memcmp(buf + i, "\r\n\r\n", 4)) { *body_at = i + 4; return (long)i; }
    }
    for (size_t i = 0; i + 1 < len; i++) {
        if (!memcmp(buf + i, "\n\n", 2)) { *body_at = i + 2; return (long)i; }
    }
    return -1;
}
static int http_status_of(const char *buf, size_t len) {
    if (len < 12 || strncmp(buf, "HTTP/", 5)) return -1;
    const char *space = memchr(buf, ' ', len < 64 ? len : 64);
    if (!space) return -1;
    int status = atoi(space + 1);
    return status >= 100 && status <= 999 ? status : -1;
}
/* Case-insensitive header lookup inside a raw header block. The value is
 * copied trimmed into out; returns 1 when present. */
static int http_raw_header(const char *buf, size_t header_len,
                           const char *name, char *out, size_t cap) {
    size_t pos = 0;
    while (pos < header_len) {
        size_t line_end = pos;
        while (line_end < header_len && buf[line_end] != '\n') line_end++;
        size_t line_len = line_end - pos;
        if (line_len > 0 && buf[pos + line_len - 1] == '\r') line_len--;
        const char *colon = memchr(buf + pos, ':', line_len);
        if (colon) {
            size_t name_len = (size_t)(colon - (buf + pos));
            if (name_len == strlen(name) &&
                !strncasecmp(buf + pos, name, name_len)) {
                const char *value = colon + 1;
                size_t value_len = line_len - name_len - 1;
                while (value_len > 0 && (*value == ' ' || *value == '\t')) {
                    value++; value_len--;
                }
                while (value_len > 0 &&
                       (value[value_len - 1] == ' ' || value[value_len - 1] == '\t'))
                    value_len--;
                if (value_len >= cap) value_len = cap - 1;
                memcpy(out, value, value_len);
                out[value_len] = 0;
                return 1;
            }
        }
        pos = line_end + 1;
    }
    return 0;
}
static int http_chunked_complete(const char *body, size_t len) {
    size_t pos = 0;
    for (;;) {
        size_t line_end = pos;
        while (line_end < len && body[line_end] != '\n') line_end++;
        if (line_end >= len) return 0;
        char size_text[32];
        size_t size_len = line_end - pos;
        if (size_len > 0 && body[pos + size_len - 1] == '\r') size_len--;
        if (size_len == 0 || size_len >= sizeof(size_text)) return 1;
        memcpy(size_text, body + pos, size_len);
        size_text[size_len] = 0;
        char *semi = strchr(size_text, ';');
        if (semi) *semi = 0;
        char *end = NULL;
        long chunk = strtol(size_text, &end, 16);
        if (end == size_text || chunk < 0) return 1; /* parse step reports it */
        pos = line_end + 1;
        if (chunk == 0) return 1;
        if (pos + (size_t)chunk > len) return 0;
        pos += (size_t)chunk;
        if (pos < len && body[pos] == '\r') pos++;
        if (pos >= len) return 0;
        if (body[pos] != '\n') return 1;
        pos++;
    }
}
static int http_response_complete(const char *buf, size_t len) {
    size_t body_at = 0;
    long header_end = http_header_end(buf, len, &body_at);
    if (header_end < 0) return 0;
    int status = http_status_of(buf, len);
    if (status < 0) return 1; /* parse step reports it */
    if ((status >= 100 && status < 200) || status == 204 || status == 304)
        return 1;
    char value[128];
    if (http_raw_header(buf, (size_t)header_end, "transfer-encoding",
                        value, sizeof(value)) &&
        strcasestr(value, "chunked"))
        return http_chunked_complete(buf + body_at, len - body_at);
    if (http_raw_header(buf, (size_t)header_end, "content-length",
                        value, sizeof(value))) {
        long want = strtol(value, NULL, 10);
        if (want < 0) return 1;
        return len - body_at >= (size_t)want;
    }
    return 0; /* no length: the body ends when the server closes */
}

typedef struct {
    int status;
    Value headers;      /* record, lowercased field names */
    char *body;         /* heap text, at most MAX_STR characters */
} HttpResponse;

static HttpResponse http_parse_response(char *buf, size_t len) {
    size_t body_at = 0;
    long header_end = http_header_end(buf, len, &body_at);
    int status = http_status_of(buf, len);
    if (header_end < 0 || status < 0)
        die("invalid http response (the server did not answer with http)");
    Value headers = make_record();
    size_t pos = 0;
    int first_line = 1;
    while (pos < (size_t)header_end) {
        size_t line_end = pos;
        while (line_end < (size_t)header_end && buf[line_end] != '\n') line_end++;
        size_t line_len = line_end - pos;
        if (line_len > 0 && buf[pos + line_len - 1] == '\r') line_len--;
        if (!first_line && line_len > 0) {
            const char *colon = memchr(buf + pos, ':', line_len);
            if (!colon) die("invalid http response (bad header line)");
            size_t name_len = (size_t)(colon - (buf + pos));
            char name[MAX_FIELD_NAME + 1];
            if (name_len == 0 || name_len > MAX_FIELD_NAME)
                die("invalid http response (bad header name)");
            memcpy(name, buf + pos, name_len);
            name[name_len] = 0;
            for (size_t i = 0; name[i]; i++)
                name[i] = (char)tolower((unsigned char)name[i]);
            const char *value = colon + 1;
            size_t value_len = line_len - name_len - 1;
            while (value_len > 0 && (*value == ' ' || *value == '\t')) {
                value++; value_len--;
            }
            while (value_len > 0 &&
                   (value[value_len - 1] == ' ' || value[value_len - 1] == '\t'))
                value_len--;
            if (value_len > MAX_HEADER_VALUE)
                die("http response header value too long (over 8192 characters)");
            char value_text[MAX_HEADER_VALUE + 1];
            memcpy(value_text, value, value_len);
            value_text[value_len] = 0;
            int at = record_find(v_rec(headers), name);
            if (at >= 0) {
                char joined[MAX_HEADER_VALUE + 8];
                const char *old = v_str(v_rec(headers)->items[at]);
                if (strlen(old) + 2 + value_len > MAX_HEADER_VALUE)
                    die("http response header value too long (over 8192 characters)");
                snprintf(joined, sizeof(joined), "%s, %s", old, value_text);
                Value joined_value = make_str(joined);
                record_set(v_rec(headers), name, joined_value);
                free_value(joined_value);
            } else {
                Value v = make_str(value_text);
                record_set(v_rec(headers), name, v);
                free_value(v);
            }
        }
        first_line = 0;
        pos = line_end + 1;
    }
    char encoding[128];
    if (http_raw_header(buf, (size_t)header_end, "content-encoding",
                        encoding, sizeof(encoding)) &&
        !http_name_is(encoding, "identity")) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "http response uses %s encoding, which Upi cannot decode yet",
                 encoding);
        die(msg);
    }
    const char *raw = buf + body_at;
    size_t raw_len = len - body_at;
    char *body = malloc(MAX_HTTP_RAW + 1);
    if (!body) die("out of memory");
    size_t body_len = 0;
    char transfer[128];
    int chunked = http_raw_header(buf, (size_t)header_end, "transfer-encoding",
                                  transfer, sizeof(transfer)) &&
                  strcasestr(transfer, "chunked") != NULL;
    if ((status >= 100 && status < 200) || status == 204 || status == 304) {
        body_len = 0;
    } else if (chunked) {
        size_t at = 0;
        for (;;) {
            size_t line_end = at;
            while (line_end < raw_len && raw[line_end] != '\n') line_end++;
            if (line_end >= raw_len) die("invalid http response (cut-off chunk)");
            char size_text[32];
            size_t size_len = line_end - at;
            if (size_len > 0 && raw[at + size_len - 1] == '\r') size_len--;
            if (size_len == 0 || size_len >= sizeof(size_text))
                die("invalid http response (bad chunk size)");
            memcpy(size_text, raw + at, size_len);
            size_text[size_len] = 0;
            char *semi = strchr(size_text, ';');
            if (semi) *semi = 0;
            char *end = NULL;
            long chunk = strtol(size_text, &end, 16);
            if (end == size_text || *end != 0 || chunk < 0)
                die("invalid http response (bad chunk size)");
            at = line_end + 1;
            if (chunk == 0) break;
            if (at + (size_t)chunk > raw_len)
                die("invalid http response (cut-off chunk)");
            if (body_len + (size_t)chunk > MAX_HTTP_RAW)
                die("http response too long");
            memcpy(body + body_len, raw + at, (size_t)chunk);
            body_len += (size_t)chunk;
            at += (size_t)chunk;
            if (at < raw_len && raw[at] == '\r') at++;
            if (at >= raw_len || raw[at] != '\n')
                die("invalid http response (bad chunk ending)");
            at++;
        }
    } else {
        char length_text[128];
        if (http_raw_header(buf, (size_t)header_end, "content-length",
                            length_text, sizeof(length_text))) {
            char *end = NULL;
            long want = strtol(length_text, &end, 10);
            if (end == length_text || *end != 0 || want < 0)
                die("invalid http response (bad content-length)");
            if (raw_len < (size_t)want)
                die("invalid http response (body cut off early)");
            raw_len = (size_t)want;
        }
        if (raw_len > MAX_HTTP_RAW) die("http response too long");
        memcpy(body, raw, raw_len);
        body_len = raw_len;
    }
    if (body_len > MAX_HTTP_RAW) {
        free(body);
        die("http response body too long");
    }
    if (memchr(body, 0, body_len)) {
        free(body);
        die("http response body is not text (it contains a zero byte)");
    }
    body[body_len] = 0;
    HttpResponse response;
    response.status = status;
    response.headers = headers;
    response.body = body;
    return response;
}

/* One request, following redirects. headers is borrowed, not consumed. */
static Value http_request(const char *method, const char *url_text,
                          const char *body, size_t body_len,
                          const char *default_content_type, Value headers) {
    char current_url[MAX_URL + 1];
    if (strlen(url_text) > MAX_URL) die("http url too long");
    strcpy(current_url, url_text);
    const char *current_method = method;
    Value current_headers = clone_value(headers);
    for (int redirects = 0;; redirects++) {
        HttpUrl url;
        parse_http_url(current_url, &url);
        StrBuf custom = { NULL, 0, 0 };
        int has_content_type = http_custom_headers(&custom, current_headers);
        StrBuf request = { NULL, 0, 0 };
        char line[MAX_URL + 256];
        snprintf(line, sizeof(line), "%s %s HTTP/1.1\r\n",
                 current_method, url.path);
        sb_puts(&request, line);
        if (url.port == http_default_port(&url))
            snprintf(line, sizeof(line), "Host: %s\r\n", url.host_header);
        else
            snprintf(line, sizeof(line), "Host: %s:%d\r\n",
                     url.host_header, url.port);
        sb_puts(&request, line);
        int has_user_agent = 0, has_accept = 0;
        if (v_kind(current_headers) == VK_RECORD) {
            for (int hi = 0; hi < v_rec(current_headers)->n; hi++) {
                if (http_name_is(v_rec(current_headers)->keys[hi], "user-agent"))
                    has_user_agent = 1;
                if (http_name_is(v_rec(current_headers)->keys[hi], "accept"))
                    has_accept = 1;
            }
        }
        if (!has_user_agent) sb_puts(&request, "User-Agent: Upi/1.0\r\n");
        if (!has_accept) sb_puts(&request, "Accept: */*\r\n");
        sb_puts(&request, "Accept-Encoding: identity\r\n");
        sb_puts(&request, "Connection: close\r\n");
        if (!strcmp(current_method, "POST")) {
            if (default_content_type && !has_content_type) {
                snprintf(line, sizeof(line), "Content-Type: %s\r\n",
                         default_content_type);
                sb_puts(&request, line);
            }
            snprintf(line, sizeof(line), "Content-Length: %zu\r\n", body_len);
            sb_puts(&request, line);
        }
        if (custom.buf) sb_puts(&request, custom.buf);
        free(custom.buf);
        sb_puts(&request, "\r\n");
        if (!strcmp(current_method, "POST") && body_len > 0)
            sb_putn(&request, body, body_len);

        HttpConn conn = http_open(&url);
        http_send_all(&conn, request.buf, request.len);
        free(request.buf);
        char *raw = malloc(MAX_HTTP_RAW + 1);
        if (!raw) die("out of memory");
        size_t raw_len = 0;
        for (;;) {
            if (http_response_complete(raw, raw_len)) break;
            if (raw_len >= MAX_HTTP_RAW) {
                char extra;
                ssize_t n = http_recv_some(&conn, &extra, 1);
                if (n > 0) die("http response too long");
                break;
            }
            ssize_t n = http_recv_some(&conn, raw + raw_len,
                                       MAX_HTTP_RAW - raw_len);
            if (n == 0) break;
            raw_len += (size_t)n;
        }
        http_close(&conn);
        raw[raw_len] = 0;
        HttpResponse response = http_parse_response(raw, raw_len);
        free(raw);

        int is_redirect = response.status == 301 || response.status == 302 ||
                          response.status == 303 || response.status == 307 ||
                          response.status == 308;
        int location_at = record_find(v_rec(response.headers), "location");
        if (is_redirect && location_at >= 0) {
            if (redirects >= MAX_HTTP_REDIRECTS)
                die("too many http redirects");
            char next_url[MAX_URL + 1];
            resolve_http_redirect(&url,
                                  v_str(v_rec(response.headers)->items[location_at]),
                                  next_url, sizeof(next_url));
            HttpUrl next;
            parse_http_url(next_url, &next);
            if (url.tls && !next.tls)
                die("refusing to follow a redirect from https to http "
                    "(that would downgrade the connection)");
            if ((strcmp(next.host, url.host) || next.port != url.port ||
                 next.tls != url.tls) &&
                v_kind(current_headers) == VK_RECORD) {
                /* Never forward credentials to a different host. */
                int auth = -1;
                for (int i = 0; i < v_rec(current_headers)->n; i++)
                    if (http_name_is(v_rec(current_headers)->keys[i],
                                     "authorization"))
                        auth = i;
                if (auth >= 0) {
                    free(v_rec(current_headers)->keys[auth]);
                    free_value(v_rec(current_headers)->items[auth]);
                    int tail = v_rec(current_headers)->n - auth - 1;
                    memmove(&v_rec(current_headers)->keys[auth],
                            &v_rec(current_headers)->keys[auth + 1],
                            sizeof(char *) * tail);
                    memmove(&v_rec(current_headers)->items[auth],
                            &v_rec(current_headers)->items[auth + 1],
                            sizeof(Value) * tail);
                    v_rec(current_headers)->n--;
                }
            }
            if (response.status == 303 ||
                ((response.status == 301 || response.status == 302) &&
                 !strcmp(current_method, "POST"))) {
                current_method = "GET";
                body = NULL;
                body_len = 0;
                default_content_type = NULL;
            }
            strcpy(current_url, next_url);
            free_value(response.headers);
            free(response.body);
            continue;
        }

        Value out = make_record();
        Value status = make_num(response.status);
        record_set(v_rec(out), "status", status);
        Value ok = make_num(response.status >= 200 && response.status < 300);
        record_set(v_rec(out), "ok", ok);
        Value body_value = make_str(response.body);
        record_set(v_rec(out), "body", body_value);
        free_value(body_value);
        record_set_owned(v_rec(out), "headers", response.headers);
        free(response.body);
        free_value(current_headers);
        return out;
    }
}

/* ---- website server (native only) ----
 * serve website on port 8080 with handle
 * serve website on port 8080 at "0.0.0.0" with handle
 *
 * The handler is an ordinary Upi function with one argument. It gets a
 * request record (method, path, query, body, headers with lowercased
 * names) and gives back either HTML text (200, text/html) or a record
 * with status, body, type, and headers fields. The default bind
 * address is 127.0.0.1, so a website is local until the program says
 * otherwise. Each connection closes after its response. Incoming
 * connections are accepted concurrently; request I/O runs on worker
 * threads, and the Upi handler runs under a VM lock so handler
 * semantics stay the same as the sequential server. There is no
 * HTTPS, authentication, or static file serving yet. */
typedef Value (*WebsiteHandler)(const char *name, Value request);

static const char *website_status_text(int status) {
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    default: return "Status";
    }
}
static int website_send_all(int fd, const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        sent += (size_t)n;
    }
    return 1;
}
static void website_send_simple(int fd, int status, const char *body,
                                int head_only) {
    char header[512];
    int n = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        status, website_status_text(status), strlen(body));
    if (n > 0) website_send_all(fd, header, (size_t)n);
    if (!head_only) website_send_all(fd, body, strlen(body));
}
static Value *website_field(Value *record, const char *name) {
    if (v_kind(*record) != VK_RECORD) return NULL;
    int at = record_find(v_rec(*record), name);
    return at >= 0 ? &v_rec(*record)->items[at] : NULL;
}
static void website_send_response(int fd, Value response, int head_only) {
    int status = 200;
    const char *body = "";
    const char *type = "text/html; charset=utf-8";
    Value *headers = NULL;
    int valid = 1;
    if (v_kind(response) == VK_STR) {
        body = v_str(response);
    } else if (v_kind(response) == VK_RECORD) {
        Value *v = website_field(&response, "status");
        if (v) {
            if (v_kind(*v) != VK_NUM || v_num(*v) != floor(v_num(*v)) ||
                v_num(*v) < 100 || v_num(*v) > 599) valid = 0;
            else status = (int)v_num(*v);
        }
        v = website_field(&response, "body");
        if (v) {
            if (v_kind(*v) != VK_STR) valid = 0;
            else body = v_str(*v);
        }
        v = website_field(&response, "type");
        if (!v) v = website_field(&response, "content-type");
        if (v) {
            if (v_kind(*v) != VK_STR || !v_str(*v)[0] ||
                strchr(v_str(*v), '\r') || strchr(v_str(*v), '\n')) valid = 0;
            else type = v_str(*v);
        }
        headers = website_field(&response, "headers");
        if (headers && v_kind(*headers) != VK_RECORD) valid = 0;
    } else {
        valid = 0;
    }
    if (!valid) {
        free_value(response);
        website_send_simple(fd, 500,
            "website handler must give HTML text or a record with "
            "status, body, type, and headers\n", head_only);
        return;
    }
    if (strlen(type) > 1024) {
        free_value(response);
        website_send_simple(fd, 500,
            "website handler gave a bad response header\n", head_only);
        return;
    }
    StrBuf out = { NULL, 0, 0 };
    char line[1280];
    snprintf(line, sizeof(line), "HTTP/1.1 %d %s\r\n",
             status, website_status_text(status));
    sb_puts(&out, line);
    snprintf(line, sizeof(line), "Content-Type: %s\r\n", type);
    sb_puts(&out, line);
    if (headers) {
        for (int i = 0; i < v_rec(*headers)->n; i++) {
            const char *name = v_rec(*headers)->keys[i];
            Value *value = &v_rec(*headers)->items[i];
            if (!http_header_name_ok(name) ||
                http_name_is(name, "content-length") ||
                http_name_is(name, "connection") ||
                http_name_is(name, "content-type") ||
                (v_kind(*value) != VK_STR && v_kind(*value) != VK_NUM)) {
                free(out.buf);
                free_value(response);
                website_send_simple(fd, 500,
                    "website handler gave a bad response header\n",
                    head_only);
                return;
            }
            char *text = value_to_text(value);
            if (strlen(text) > MAX_HEADER_VALUE ||
                strchr(text, '\r') || strchr(text, '\n')) {
                free(text);
                free(out.buf);
                free_value(response);
                website_send_simple(fd, 500,
                    "website handler gave a bad response header\n",
                    head_only);
                return;
            }
            sb_puts(&out, name);
            sb_puts(&out, ": ");
            sb_puts(&out, text);
            sb_puts(&out, "\r\n");
            free(text);
        }
    }
    snprintf(line, sizeof(line),
             "Content-Length: %zu\r\nConnection: close\r\n\r\n",
             strlen(body));
    sb_puts(&out, line);
    website_send_all(fd, out.buf, out.len);
    free(out.buf);
    if (!head_only && body[0]) website_send_all(fd, body, strlen(body));
    free_value(response);
}
static long website_header_end(const char *buf, size_t len) {
    for (size_t i = 0; i + 3 < len; i++)
        if (!memcmp(buf + i, "\r\n\r\n", 4)) return (long)i + 4;
    for (size_t i = 0; i + 1 < len; i++)
        if (!memcmp(buf + i, "\n\n", 2)) return (long)i + 2;
    return -1;
}
static void website_unlock(void) {
#ifdef UPI_HAVE_THREADS
    pthread_mutex_unlock(&upi_vm_lock);
#endif
}
static void website_handle_connection(int fd, const char *handler_name,
                                      WebsiteHandler handler) {
    struct timeval timeout = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    char *raw = malloc(MAX_HTTP_RAW + 1);
    if (!raw) die("out of memory");
    size_t len = 0;
    long header_end = -1;
    while (header_end < 0) {
        if (len >= MAX_HTTP_RAW) {
            website_send_simple(fd, 413, "request headers too large\n", 0);
            free(raw);
            return;
        }
        ssize_t n = recv(fd, raw + len, MAX_HTTP_RAW - len, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { free(raw); return; }
        len += (size_t)n;
        header_end = website_header_end(raw, len);
    }
    raw[len] = 0;
    /* Read the body before taking the VM lock so a slow client does
     * not stall other connections. Content-Length is parsed from the
     * raw headers; the later record parse still validates them. */
    long early_length = 0;
    {
        char *headers_text = strndup(raw, (size_t)header_end);
        if (headers_text) {
            char *cl = strcasestr(headers_text, "content-length:");
            if (cl) early_length = strtol(cl + 15, NULL, 10);
            free(headers_text);
        }
    }
    if (early_length < 0) early_length = 0;
    if (early_length > 0 && early_length <= MAX_HTTP_REQUEST_BODY) {
        size_t wanted_early = (size_t)header_end + (size_t)early_length;
        if (wanted_early > (size_t)MAX_HTTP_RAW) wanted_early = (size_t)MAX_HTTP_RAW;
        if (wanted_early > len) {
            char *grown = realloc(raw, wanted_early + 1);
            if (!grown) die("out of memory");
            raw = grown;
        }
        while (len < wanted_early) {
            ssize_t n = recv(fd, raw + len, wanted_early - len, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            len += (size_t)n;
        }
        raw[len] = 0;
    }
#ifdef UPI_HAVE_THREADS
    pthread_mutex_lock(&upi_vm_lock);
#endif
    char method[16], target[MAX_URL + 1], version[16];
    if (sscanf(raw, "%15s %8192s %15s", method, target, version) != 3 ||
        (strcmp(version, "HTTP/1.1") && strcmp(version, "HTTP/1.0")) ||
        target[0] != '/') {
        website_send_simple(fd, 400, "bad request\n", 0);
        free(raw);
        website_unlock();
        return;
    }
    for (const char *p = method; *p; p++) {
        if (!isupper((unsigned char)*p)) {
            website_send_simple(fd, 400, "bad request method\n", 0);
            free(raw);
            website_unlock();
        return;
        }
    }
    int head_only = !strcmp(method, "HEAD");
    Value headers = make_record();
    long content_length = 0;
    int has_content_length = 0;
    int chunked = 0;
    int expect_continue = 0;
    char *save = NULL;
    char *copy = strndup(raw, (size_t)header_end);
    if (!copy) die("out of memory");
    char *line = strtok_r(copy, "\r\n", &save); /* request line */
    int bad_header = 0;
    while ((line = strtok_r(NULL, "\r\n", &save)) != NULL) {
        char *colon = strchr(line, ':');
        if (!colon) { bad_header = 1; break; }
        *colon = 0;
        char *value = colon + 1;
        while (*value == ' ' || *value == '\t') value++;
        char *end = value + strlen(value);
        while (end > value && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = 0;
        /* A long header name must be a 400, never a dead server:
         * record_set would die() on a field name over MAX_FIELD_NAME. */
        if (!http_header_name_ok(line) ||
            strlen(line) > MAX_FIELD_NAME ||
            strlen(value) > MAX_HEADER_VALUE) {
            bad_header = 1;
            break;
        }
        for (char *p = line; *p; p++) *p = tolower((unsigned char)*p);
        if (!strcmp(line, "content-length")) {
            char *num_end;
            errno = 0;
            long parsed = strtol(value, &num_end, 10);
            if (errno || *num_end || parsed < 0) bad_header = 1;
            if (has_content_length && parsed != content_length)
                bad_header = 1;
            content_length = parsed;
            has_content_length = 1;
        } else if (!strcmp(line, "transfer-encoding") &&
                   strcasestr(value, "chunked")) {
            chunked = 1;
        } else if (!strcmp(line, "expect") &&
                   !strcasecmp(value, "100-continue")) {
            expect_continue = 1;
        }
        int at = record_find(v_rec(headers), line);
        if (at < 0 && v_rec(headers)->n >= MAX_HTTP_HEADERS) {
            /* Same reason: too many headers is a 400, not a crash. */
            bad_header = 1;
            break;
        }
        if (at >= 0 && v_kind(v_rec(headers)->items[at]) == VK_STR) {
            char combined[MAX_HEADER_VALUE + 1];
            if (snprintf(combined, sizeof(combined), "%s, %s",
                         v_str(v_rec(headers)->items[at]), value) >=
                (int)sizeof(combined)) {
                bad_header = 1;
                break;
            }
            Value combined_value = make_str(combined);
            record_set(v_rec(headers), line, combined_value);
            free_value(combined_value);
        } else {
            Value header_value = make_str(value);
            record_set(v_rec(headers), line, header_value);
            free_value(header_value);
        }
    }
    free(copy);
    if (bad_header) {
        free_value(headers);
        website_send_simple(fd, 400, "bad request header\n", head_only);
        free(raw);
        website_unlock();
        return;
    }
    if (chunked) {
        free_value(headers);
        website_send_simple(fd, 501,
            "chunked request bodies are not supported yet\n", head_only);
        free(raw);
        website_unlock();
        return;
    }
    if (content_length > MAX_HTTP_REQUEST_BODY) {
        /* Drain what the client already sent (bounded) so closing
         * the socket does not reset away the 413 response. */
        long buffered = (long)len - header_end;
        long remaining = content_length - (buffered > 0 ? buffered : 0);
        if (remaining > MAX_HTTP_RAW) remaining = MAX_HTTP_RAW;
        char sink[8192];
        while (remaining > 0) {
            size_t want = remaining > (long)sizeof(sink)
                ? sizeof(sink) : (size_t)remaining;
            ssize_t n = recv(fd, sink, want, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            remaining -= n;
        }
        free_value(headers);
        website_send_simple(fd, 413,
            "request body too large\n", head_only);
        free(raw);
        website_unlock();
        return;
    }
    if (expect_continue)
        website_send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n", 25);
    size_t wanted = (size_t)header_end + (size_t)content_length;
    while (len < wanted) {
        if (wanted > MAX_HTTP_RAW) break;
        ssize_t n = recv(fd, raw + len, MAX_HTTP_RAW - len, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        len += (size_t)n;
    }
    if (len < wanted) {
        free_value(headers);
        website_send_simple(fd, 400, "request body cut off early\n",
                            head_only);
        free(raw);
        website_unlock();
        return;
    }
    const char *body = raw + header_end;
    if (memchr(body, 0, (size_t)content_length)) {
        free_value(headers);
        website_send_simple(fd, 400, "request body must be text\n",
                            head_only);
        free(raw);
        website_unlock();
        return;
    }
    (void)has_content_length;
    char path[MAX_URL + 1], query[MAX_URL + 1];
    strcpy(path, target);
    query[0] = 0;
    char *question = strchr(path, '?');
    if (question) {
        strcpy(query, question + 1);
        *question = 0;
    }
    Value request = make_record();
    Value field;
    field = make_str(method); record_set(v_rec(request), "method", field); free_value(field);
    field = make_str(path); record_set(v_rec(request), "path", field); free_value(field);
    field = make_str(query); record_set(v_rec(request), "query", field); free_value(field);
    field = make_str_len(body, (size_t)content_length); record_set(v_rec(request), "body", field); free_value(field);
    record_set_owned(v_rec(request), "headers", headers);
    free(raw);
    /* A runtime error in the handler is a 500, not a dead server. */
    TryHandler *guard = calloc(1, sizeof(TryHandler));
    if (!guard) die("out of memory");
    guard->call_depth = call_depth;
    guard->call_stack_depth = call_stack_depth;
    guard->scope = cur_scope;
    guard->next = try_top;
    try_top = guard;
    if (setjmp(guard->buf) != 0) {
        try_top = guard->next;
        call_depth = guard->call_depth;
        call_stack_depth = guard->call_stack_depth;
        cur_scope = guard->scope;
        returning = 0;
        char body[1200];
        snprintf(body, sizeof(body), "website handler error: %s\n",
                 guard->message);
        free(guard);
        website_send_simple(fd, 500, body, head_only);
        website_unlock();
        return;
    }
    Value response = handler(handler_name, request); /* consumes request */
    try_top = guard->next;
    free(guard);
    website_send_response(fd, response, head_only);
    website_unlock();
}
static int website_port(Value port_value) {
    double port;
    if (v_kind(port_value) == VK_STR) {
        const char *text = v_str(port_value);
        if (!text[0]) die("website port needs a whole number from 0 to 65535");
        for (const char *p = text; *p; p++)
            if (!isdigit((unsigned char)*p))
                die("website port needs a whole number from 0 to 65535");
        port = strtod(text, NULL);
    } else if (v_kind(port_value) == VK_NUM) {
        port = v_num(port_value);
    } else {
        die("website port needs a whole number from 0 to 65535");
        port = 0;
    }
    free_value(port_value);
    if (port != floor(port) || port < 0 || port > 65535)
        die("website port needs a whole number from 0 to 65535");
    return (int)port;
}
#ifdef UPI_HAVE_THREADS
static void *website_thread_main(void *arg) {
    typedef struct {
        int fd;
        const char *handler_name;
        WebsiteHandler handler;
    } WebsiteJob;
    WebsiteJob *job = arg;
    website_handle_connection(job->fd, job->handler_name, job->handler);
    close(job->fd);
    free(job);
    return NULL;
}
#endif
static void serve_website(Value port_value, Value host_value,
                          const char *handler_name,
                          WebsiteHandler handler) {
    int port = website_port(port_value);
    char host[512];
    strcpy(host, "127.0.0.1");
    if (v_kind(host_value) == VK_STR) {
        if (!v_str(host_value)[0]) die("website host cannot be empty text");
        if (strlen(v_str(host_value)) >= sizeof(host))
            die("website host is too long");
        strcpy(host, v_str(host_value));
    } else if (v_kind(host_value) != VK_NULL) {
        die("website host needs text, like at \"127.0.0.1\"");
    }
    free_value(host_value);
    char port_text[16];
    snprintf(port_text, sizeof(port_text), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo *result = NULL;
    int gai = getaddrinfo(host, port_text, &hints, &result);
    if (gai != 0) {
        char buf[2048];
        snprintf(buf, sizeof(buf), "cannot find website host '%s': %s",
                 host, gai_strerror(gai));
        die(buf);
    }
    int listener = -1;
    int saved_errno = 0;
    for (struct addrinfo *ai = result; ai; ai = ai->ai_next) {
        listener = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (listener < 0) { saved_errno = errno; continue; }
        int yes = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        if (bind(listener, ai->ai_addr, ai->ai_addrlen) == 0 &&
            listen(listener, 16) == 0)
            break;
        saved_errno = errno;
        close(listener);
        listener = -1;
    }
    freeaddrinfo(result);
    if (listener < 0) {
        char buf[2048];
        snprintf(buf, sizeof(buf),
                 "cannot serve website on %s:%d: %s",
                 host, port, strerror(saved_errno));
        die(buf);
    }
    struct sockaddr_storage address;
    socklen_t address_len = sizeof(address);
    int actual_port = port;
    if (getsockname(listener, (struct sockaddr *)&address,
                    &address_len) == 0) {
        if (address.ss_family == AF_INET)
            actual_port = ntohs(((struct sockaddr_in *)&address)->sin_port);
        else if (address.ss_family == AF_INET6)
            actual_port = ntohs(((struct sockaddr_in6 *)&address)->sin6_port);
    }
    signal(SIGPIPE, SIG_IGN);
    printf("Upi website listening on http://%s:%d/\n", host, actual_port);
    fflush(stdout);
#ifdef UPI_HAVE_THREADS
    listen(listener, 128);
#endif
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) continue;
            char buf[256];
            snprintf(buf, sizeof(buf), "website accept failed: %s",
                     strerror(errno));
            die(buf);
        }
#ifdef UPI_HAVE_THREADS
        typedef struct {
            int fd;
            const char *handler_name;
            WebsiteHandler handler;
        } WebsiteJob;
        WebsiteJob *job = malloc(sizeof(WebsiteJob));
        if (!job) { close(fd); die("out of memory"); }
        job->fd = fd;
        job->handler_name = handler_name;
        job->handler = handler;
        pthread_t thread;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&thread, &attr, website_thread_main, job) != 0) {
            pthread_attr_destroy(&attr);
            website_handle_connection(fd, handler_name, handler);
            close(fd);
            free(job);
        } else {
            pthread_attr_destroy(&attr);
        }
#else
        website_handle_connection(fd, handler_name, handler);
        close(fd);
#endif
    }
}

#else /* UPI_NO_NETWORK: browser/WASI stubs, same clear errors */
typedef Value (*WebsiteHandler)(const char *name, Value request);
static Value http_request(const char *method, const char *url_text,
                          const char *body, size_t body_len,
                          const char *default_content_type, Value headers) {
    (void)method; (void)url_text; (void)body; (void)body_len;
    (void)default_content_type; (void)headers;
    die("http get/post is native only (not available in the browser playground)");
    return make_null();
}
static void serve_website(Value port_value, Value host_value,
                          const char *handler_name,
                          WebsiteHandler handler) {
    (void)port_value; (void)host_value; (void)handler_name; (void)handler;
    die("serve website is native only (not available in the browser playground)");
}
#endif /* UPI_NO_NETWORK */

#ifdef UPI_HAVE_THREADS
typedef struct {
    char *url;
    Value result;
    char error[1024];
    int failed;
} HttpGetJob;
static void *http_get_job_main(void *arg) {
    HttpGetJob *job = arg;
    upi_http_worker = 1;
    if (setjmp(upi_http_worker_jump) == 0) {
        Value headers = make_null();
        job->result = http_request("GET", job->url, NULL, 0, NULL, headers);
        free_value(headers);
    } else {
        job->failed = 1;
        snprintf(job->error, sizeof(job->error), "%s", upi_http_worker_error);
        job->result = make_null();
    }
    upi_http_worker = 0;
    return NULL;
}
typedef struct {
    int id;
    pthread_t thread;
    HttpGetJob job;
    int used;
} HttpTask;
static HttpTask *http_tasks = NULL;
static int n_http_tasks = 0, cap_http_tasks = 0;
static int next_http_task_id = 1;
static pthread_mutex_t http_task_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static Value eval_async_builtin(const char *name, Value *args, int nargs) {
    (void)nargs;
    if (!strcmp(name, "httpgetall")) {
        Value listv = args[0];
        if (v_kind(listv) != VK_LIST) die("http get all needs a list of URLs");
        int n = v_list(listv)->n;
        char **urls = calloc((size_t)(n > 0 ? n : 1), sizeof(char *));
        if (!urls) die("out of memory");
        for (int i = 0; i < n; i++) {
            if (v_kind(v_list(listv)->items[i]) != VK_STR)
                die("http get all needs a list of URLs as text");
            urls[i] = strdup(v_str(v_list(listv)->items[i]));
            if (!urls[i]) die("out of memory");
        }
        free_value(listv);
        Value out = make_list();
#ifdef UPI_HAVE_THREADS
        HttpGetJob *jobs = calloc((size_t)(n > 0 ? n : 1), sizeof(HttpGetJob));
        pthread_t *threads = calloc((size_t)(n > 0 ? n : 1), sizeof(pthread_t));
        if (!jobs || !threads) die("out of memory");
        for (int i = 0; i < n; i++) {
            jobs[i].url = urls[i];
            if (pthread_create(&threads[i], NULL, http_get_job_main, &jobs[i]) != 0)
                die("cannot start concurrent http request");
        }
        for (int i = 0; i < n; i++) pthread_join(threads[i], NULL);
        for (int i = 0; i < n; i++) {
            if (jobs[i].failed) {
                for (int k = 0; k < n; k++) {
                    if (!jobs[k].failed) free_value(jobs[k].result);
                    free(urls[k]);
                }
                free(jobs); free(threads); free(urls);
                die(jobs[i].error);
            }
            list_push_owned(v_list(out), jobs[i].result);
        }
        free(jobs); free(threads);
#else
        for (int i = 0; i < n; i++) {
            Value headers = make_null();
            Value reply = http_request("GET", urls[i], NULL, 0, NULL, headers);
            free_value(headers);
            list_push_owned(v_list(out), reply);
        }
#endif
        for (int i = 0; i < n; i++) free(urls[i]);
        free(urls);
        return out;
    }
    if (!strcmp(name, "starthttpget")) {
        Value urlv = args[0];
        const char *url = need_text(&urlv, "start http get needs a URL as text");
#ifdef UPI_HAVE_THREADS
        pthread_mutex_lock(&http_task_lock);
        if (n_http_tasks == cap_http_tasks) {
            int cap = cap_http_tasks ? cap_http_tasks * 2 : 8;
            HttpTask *grown = realloc(http_tasks, sizeof(HttpTask) * (size_t)cap);
            if (!grown) die("out of memory");
            http_tasks = grown;
            cap_http_tasks = cap;
        }
        HttpTask *task = &http_tasks[n_http_tasks++];
        memset(task, 0, sizeof(*task));
        task->id = next_http_task_id++;
        task->used = 1;
        task->job.url = strdup(url);
        if (!task->job.url) die("out of memory");
        if (pthread_create(&task->thread, NULL, http_get_job_main, &task->job) != 0)
            die("cannot start http task");
        int id = task->id;
        pthread_mutex_unlock(&http_task_lock);
        free_value(urlv);
        Value rec = make_record();
        Value kind = make_str("http");
        Value idv = make_num(id);
        record_set(v_rec(rec), "kind", kind);
        record_set(v_rec(rec), "id", idv);
        free_value(kind);
        free_value(idv);
        return rec;
#else
        Value headers = make_null();
        Value reply = http_request("GET", url, NULL, 0, NULL, headers);
        free_value(headers);
        free_value(urlv);
        return reply;
#endif
    }
    /* finish task */
    Value taskv = args[0];
#ifdef UPI_HAVE_THREADS
    if (v_kind(taskv) != VK_RECORD) die("finish needs a task from start http get");
    int at = record_find(v_rec(taskv), "id");
    if (at < 0 || v_kind(v_rec(taskv)->items[at]) != VK_NUM)
        die("finish needs a task from start http get");
    int id = (int)v_num(v_rec(taskv)->items[at]);
    free_value(taskv);
    pthread_mutex_lock(&http_task_lock);
    HttpTask *task = NULL;
    for (int i = 0; i < n_http_tasks; i++)
        if (http_tasks[i].used && http_tasks[i].id == id) task = &http_tasks[i];
    if (!task) {
        pthread_mutex_unlock(&http_task_lock);
        die("that http task is already finished or unknown");
    }
    pthread_t thread = task->thread;
    pthread_mutex_unlock(&http_task_lock);
    pthread_join(thread, NULL);
    pthread_mutex_lock(&http_task_lock);
    task = NULL;
    for (int i = 0; i < n_http_tasks; i++)
        if (http_tasks[i].used && http_tasks[i].id == id) task = &http_tasks[i];
    if (!task) {
        pthread_mutex_unlock(&http_task_lock);
        die("that http task is already finished or unknown");
    }
    task->used = 0;
    Value result = task->job.result;
    int failed = task->job.failed;
    char error[1024];
    snprintf(error, sizeof(error), "%s", task->job.error);
    free(task->job.url);
    pthread_mutex_unlock(&http_task_lock);
    if (failed) {
        free_value(result);
        die(error);
    }
    return result;
#else
    return taskv;
#endif
}

/* ---- GPU builtins (CUDA, with CPU fallback) ----
 * The gpu phrases compute on flat lists of numbers in float32, the
 * working precision of AI/data code. CUDA is loaded at runtime with
 * dlopen, so the binary builds and runs with no CUDA toolkit and no
 * GPU present: without libcuda, or for small inputs where transfer
 * overhead would dominate, the same operations run on the CPU with
 * the same results. UPI_GPU=0 forces the CPU path; UPI_GPU=1 forces
 * the GPU path whenever a device is present, however small the
 * input. Kernels ship as embedded PTX, JIT-compiled by the driver,
 * so no nvcc is needed at build or run time. */
#ifdef UPI_HAVE_GPU
typedef int UpiCuResult;
typedef int UpiCuDevice;
typedef void *UpiCuContext;
typedef void *UpiCuModule;
typedef void *UpiCuFunction;
typedef unsigned long long UpiCuDevicePtr;

typedef UpiCuResult (*UpiCuInitFn)(unsigned);
typedef UpiCuResult (*UpiCuDeviceGetCountFn)(int *);
typedef UpiCuResult (*UpiCuDeviceGetFn)(UpiCuDevice *, int);
typedef UpiCuResult (*UpiCuDeviceGetNameFn)(char *, int, UpiCuDevice);
typedef UpiCuResult (*UpiCuDeviceTotalMemFn)(size_t *, UpiCuDevice);
typedef UpiCuResult (*UpiCuDeviceGetAttributeFn)(int *, int, UpiCuDevice);
typedef UpiCuResult (*UpiCuPrimaryCtxRetainFn)(UpiCuContext *, UpiCuDevice);
typedef UpiCuResult (*UpiCuCtxSetCurrentFn)(UpiCuContext);
typedef UpiCuResult (*UpiCuModuleLoadDataFn)(UpiCuModule *, const void *);
typedef UpiCuResult (*UpiCuModuleGetFunctionFn)(UpiCuFunction *, UpiCuModule,
                                                const char *);
typedef UpiCuResult (*UpiCuMemAllocFn)(UpiCuDevicePtr *, size_t);
typedef UpiCuResult (*UpiCuMemFreeFn)(UpiCuDevicePtr);
typedef UpiCuResult (*UpiCuMemcpyFn)(UpiCuDevicePtr, const void *, size_t);
typedef UpiCuResult (*UpiCuMemcpyDtoHFn)(void *, UpiCuDevicePtr, size_t);
typedef UpiCuResult (*UpiCuLaunchKernelFn)(UpiCuFunction, unsigned, unsigned,
                                           unsigned, unsigned, unsigned,
                                           unsigned, unsigned, void *,
                                           void **, void **);
typedef UpiCuResult (*UpiCuCtxSynchronizeFn)(void);
typedef UpiCuResult (*UpiCuGetErrorStringFn)(UpiCuResult, const char **);

typedef struct {
    int tried;
    int ok;
    void *lib;
    UpiCuContext ctx;
    UpiCuModule module;
    UpiCuFunction fn_add, fn_mul, fn_relu, fn_sum, fn_dot, fn_matmul;
    UpiCuCtxSetCurrentFn ctx_set_current;
    UpiCuMemAllocFn mem_alloc;
    UpiCuMemFreeFn mem_free;
    UpiCuMemcpyFn memcpy_htod;
    UpiCuMemcpyDtoHFn memcpy_dtoh;
    UpiCuLaunchKernelFn launch;
    UpiCuCtxSynchronizeFn synchronize;
    UpiCuGetErrorStringFn error_string;
    char name[256];
    size_t total_mem;
    int major, minor;
} UpiGpu;

static UpiGpu upi_gpu;
static pthread_mutex_t upi_gpu_lock = PTHREAD_MUTEX_INITIALIZER;

static const char upi_gpu_ptx[] =
".version 7.0\n"
".target sm_50\n"
".address_size 64\n"
"\n"
".visible .entry gpu_add(\n"
"    .param .u64 a, .param .u64 b, .param .u64 out, .param .u32 n)\n"
"{\n"
"    .reg .pred %p<2>;\n"
"    .reg .f32 %f<4>;\n"
"    .reg .b32 %r<6>;\n"
"    .reg .b64 %rd<10>;\n"
"    ld.param.u64 %rd1, [a];\n"
"    ld.param.u64 %rd2, [b];\n"
"    ld.param.u64 %rd3, [out];\n"
"    ld.param.u32 %r5, [n];\n"
"    mov.u32 %r1, %ctaid.x;\n"
"    mov.u32 %r2, %ntid.x;\n"
"    mov.u32 %r3, %tid.x;\n"
"    mad.lo.s32 %r4, %r1, %r2, %r3;\n"
"    setp.ge.u32 %p1, %r4, %r5;\n"
"    @%p1 bra done;\n"
"    cvt.u64.u32 %rd4, %r4;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd5, %rd1, %rd4;\n"
"    ld.global.f32 %f1, [%rd5];\n"
"    add.s64 %rd6, %rd2, %rd4;\n"
"    ld.global.f32 %f2, [%rd6];\n"
"    add.f32 %f3, %f1, %f2;\n"
"    add.s64 %rd7, %rd3, %rd4;\n"
"    st.global.f32 [%rd7], %f3;\n"
"done:\n"
"    ret;\n"
"}\n"
"\n"
".visible .entry gpu_mul(\n"
"    .param .u64 a, .param .u64 b, .param .u64 out, .param .u32 n)\n"
"{\n"
"    .reg .pred %p<2>;\n"
"    .reg .f32 %f<4>;\n"
"    .reg .b32 %r<6>;\n"
"    .reg .b64 %rd<10>;\n"
"    ld.param.u64 %rd1, [a];\n"
"    ld.param.u64 %rd2, [b];\n"
"    ld.param.u64 %rd3, [out];\n"
"    ld.param.u32 %r5, [n];\n"
"    mov.u32 %r1, %ctaid.x;\n"
"    mov.u32 %r2, %ntid.x;\n"
"    mov.u32 %r3, %tid.x;\n"
"    mad.lo.s32 %r4, %r1, %r2, %r3;\n"
"    setp.ge.u32 %p1, %r4, %r5;\n"
"    @%p1 bra done;\n"
"    cvt.u64.u32 %rd4, %r4;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd5, %rd1, %rd4;\n"
"    ld.global.f32 %f1, [%rd5];\n"
"    add.s64 %rd6, %rd2, %rd4;\n"
"    ld.global.f32 %f2, [%rd6];\n"
"    mul.f32 %f3, %f1, %f2;\n"
"    add.s64 %rd7, %rd3, %rd4;\n"
"    st.global.f32 [%rd7], %f3;\n"
"done:\n"
"    ret;\n"
"}\n"
"\n"
".visible .entry gpu_relu(\n"
"    .param .u64 a, .param .u64 out, .param .u32 n)\n"
"{\n"
"    .reg .pred %p<2>;\n"
"    .reg .f32 %f<4>;\n"
"    .reg .b32 %r<6>;\n"
"    .reg .b64 %rd<10>;\n"
"    ld.param.u64 %rd1, [a];\n"
"    ld.param.u64 %rd3, [out];\n"
"    ld.param.u32 %r5, [n];\n"
"    mov.u32 %r1, %ctaid.x;\n"
"    mov.u32 %r2, %ntid.x;\n"
"    mov.u32 %r3, %tid.x;\n"
"    mad.lo.s32 %r4, %r1, %r2, %r3;\n"
"    setp.ge.u32 %p1, %r4, %r5;\n"
"    @%p1 bra done;\n"
"    cvt.u64.u32 %rd4, %r4;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd5, %rd1, %rd4;\n"
"    ld.global.f32 %f1, [%rd5];\n"
"    mov.f32 %f2, 0f00000000;\n"
"    max.f32 %f3, %f1, %f2;\n"
"    add.s64 %rd7, %rd3, %rd4;\n"
"    st.global.f32 [%rd7], %f3;\n"
"done:\n"
"    ret;\n"
"}\n"
"\n"
".visible .entry gpu_sum(\n"
"    .param .u64 a, .param .u64 out, .param .u32 n)\n"
"{\n"
"    .reg .pred %p<2>;\n"
"    .reg .f32 %f<4>;\n"
"    .reg .b32 %r<6>;\n"
"    .reg .b64 %rd<10>;\n"
"    ld.param.u64 %rd1, [a];\n"
"    ld.param.u64 %rd3, [out];\n"
"    ld.param.u32 %r5, [n];\n"
"    mov.u32 %r1, %ctaid.x;\n"
"    mov.u32 %r2, %ntid.x;\n"
"    mov.u32 %r3, %tid.x;\n"
"    mad.lo.s32 %r4, %r1, %r2, %r3;\n"
"    setp.ge.u32 %p1, %r4, %r5;\n"
"    @%p1 bra done;\n"
"    cvt.u64.u32 %rd4, %r4;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd5, %rd1, %rd4;\n"
"    ld.global.f32 %f1, [%rd5];\n"
"    atom.add.f32 %f3, [%rd3], %f1;\n"
"done:\n"
"    ret;\n"
"}\n"
"\n"
".visible .entry gpu_dot(\n"
"    .param .u64 a, .param .u64 b, .param .u64 out, .param .u32 n)\n"
"{\n"
"    .reg .pred %p<2>;\n"
"    .reg .f32 %f<5>;\n"
"    .reg .b32 %r<6>;\n"
"    .reg .b64 %rd<10>;\n"
"    ld.param.u64 %rd1, [a];\n"
"    ld.param.u64 %rd2, [b];\n"
"    ld.param.u64 %rd3, [out];\n"
"    ld.param.u32 %r5, [n];\n"
"    mov.u32 %r1, %ctaid.x;\n"
"    mov.u32 %r2, %ntid.x;\n"
"    mov.u32 %r3, %tid.x;\n"
"    mad.lo.s32 %r4, %r1, %r2, %r3;\n"
"    setp.ge.u32 %p1, %r4, %r5;\n"
"    @%p1 bra done;\n"
"    cvt.u64.u32 %rd4, %r4;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd5, %rd1, %rd4;\n"
"    ld.global.f32 %f1, [%rd5];\n"
"    add.s64 %rd6, %rd2, %rd4;\n"
"    ld.global.f32 %f2, [%rd6];\n"
"    mul.f32 %f4, %f1, %f2;\n"
"    atom.add.f32 %f3, [%rd3], %f4;\n"
"done:\n"
"    ret;\n"
"}\n"
"\n"
".visible .entry gpu_matmul(\n"
"    .param .u64 a, .param .u64 b, .param .u64 out,\n"
"    .param .u32 m, .param .u32 k, .param .u32 n)\n"
"{\n"
"    .reg .pred %p<3>;\n"
"    .reg .f32 %f<6>;\n"
"    .reg .b32 %r<16>;\n"
"    .reg .b64 %rd<12>;\n"
"    ld.param.u64 %rd1, [a];\n"
"    ld.param.u64 %rd2, [b];\n"
"    ld.param.u64 %rd3, [out];\n"
"    ld.param.u32 %r10, [m];\n"
"    ld.param.u32 %r11, [k];\n"
"    ld.param.u32 %r12, [n];\n"
"    mov.u32 %r1, %ctaid.x;\n"
"    mov.u32 %r2, %ntid.x;\n"
"    mov.u32 %r3, %tid.x;\n"
"    mad.lo.s32 %r4, %r1, %r2, %r3;\n"
"    mul.lo.u32 %r5, %r10, %r12;\n"
"    setp.ge.u32 %p1, %r4, %r5;\n"
"    @%p1 bra done;\n"
"    div.u32 %r6, %r4, %r12;\n"
"    rem.u32 %r7, %r4, %r12;\n"
"    mov.f32 %f3, 0f00000000;\n"
"    mov.u32 %r8, 0;\n"
"loop:\n"
"    setp.ge.u32 %p2, %r8, %r11;\n"
"    @%p2 bra store;\n"
"    mad.lo.s32 %r9, %r6, %r11, %r8;\n"
"    cvt.u64.u32 %rd4, %r9;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd5, %rd1, %rd4;\n"
"    ld.global.f32 %f1, [%rd5];\n"
"    mad.lo.s32 %r9, %r8, %r12, %r7;\n"
"    cvt.u64.u32 %rd4, %r9;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd6, %rd2, %rd4;\n"
"    ld.global.f32 %f2, [%rd6];\n"
"    fma.rn.f32 %f3, %f1, %f2, %f3;\n"
"    add.u32 %r8, %r8, 1;\n"
"    bra loop;\n"
"store:\n"
"    cvt.u64.u32 %rd4, %r4;\n"
"    shl.b64 %rd4, %rd4, 2;\n"
"    add.s64 %rd7, %rd3, %rd4;\n"
"    st.global.f32 [%rd7], %f3;\n"
"done:\n"
"    ret;\n"
"}\n";

static void *gpu_sym(void *lib, const char *name) {
    return dlsym(lib, name);
}

/* Probe once. Any failure leaves ok=0 and the CPU path takes over;
 * a missing GPU is a normal result, never an error. */
static int gpu_init_locked(void) {
    if (upi_gpu.tried) return upi_gpu.ok;
    upi_gpu.tried = 1;
    const char *env = getenv("UPI_GPU");
    if (env && (!strcmp(env, "0") || !strcmp(env, "cpu"))) return 0;
    void *lib = dlopen("libcuda.so.1", RTLD_NOW);
    if (!lib) lib = dlopen("libcuda.so", RTLD_NOW);
    if (!lib) return 0;
    UpiCuInitFn cu_init = (UpiCuInitFn)gpu_sym(lib, "cuInit");
    UpiCuDeviceGetCountFn get_count =
        (UpiCuDeviceGetCountFn)gpu_sym(lib, "cuDeviceGetCount");
    UpiCuDeviceGetFn get_device =
        (UpiCuDeviceGetFn)gpu_sym(lib, "cuDeviceGet");
    UpiCuDeviceGetNameFn get_name =
        (UpiCuDeviceGetNameFn)gpu_sym(lib, "cuDeviceGetName");
    UpiCuDeviceTotalMemFn total_mem =
        (UpiCuDeviceTotalMemFn)gpu_sym(lib, "cuDeviceTotalMem_v2");
    if (!total_mem)
        total_mem = (UpiCuDeviceTotalMemFn)gpu_sym(lib, "cuDeviceTotalMem");
    UpiCuDeviceGetAttributeFn get_attr =
        (UpiCuDeviceGetAttributeFn)gpu_sym(lib, "cuDeviceGetAttribute");
    UpiCuPrimaryCtxRetainFn retain =
        (UpiCuPrimaryCtxRetainFn)gpu_sym(lib, "cuDevicePrimaryCtxRetain");
    UpiCuCtxSetCurrentFn set_current =
        (UpiCuCtxSetCurrentFn)gpu_sym(lib, "cuCtxSetCurrent");
    UpiCuModuleLoadDataFn load_data =
        (UpiCuModuleLoadDataFn)gpu_sym(lib, "cuModuleLoadData");
    UpiCuModuleGetFunctionFn get_function =
        (UpiCuModuleGetFunctionFn)gpu_sym(lib, "cuModuleGetFunction");
    UpiCuMemAllocFn mem_alloc =
        (UpiCuMemAllocFn)gpu_sym(lib, "cuMemAlloc_v2");
    if (!mem_alloc) mem_alloc = (UpiCuMemAllocFn)gpu_sym(lib, "cuMemAlloc");
    UpiCuMemFreeFn mem_free = (UpiCuMemFreeFn)gpu_sym(lib, "cuMemFree_v2");
    if (!mem_free) mem_free = (UpiCuMemFreeFn)gpu_sym(lib, "cuMemFree");
    UpiCuMemcpyFn memcpy_htod =
        (UpiCuMemcpyFn)gpu_sym(lib, "cuMemcpyHtoD_v2");
    if (!memcpy_htod) memcpy_htod = (UpiCuMemcpyFn)gpu_sym(lib, "cuMemcpyHtoD");
    UpiCuMemcpyDtoHFn memcpy_dtoh =
        (UpiCuMemcpyDtoHFn)gpu_sym(lib, "cuMemcpyDtoH_v2");
    if (!memcpy_dtoh)
        memcpy_dtoh = (UpiCuMemcpyDtoHFn)gpu_sym(lib, "cuMemcpyDtoH");
    UpiCuLaunchKernelFn launch =
        (UpiCuLaunchKernelFn)gpu_sym(lib, "cuLaunchKernel");
    UpiCuCtxSynchronizeFn synchronize =
        (UpiCuCtxSynchronizeFn)gpu_sym(lib, "cuCtxSynchronize");
    UpiCuGetErrorStringFn error_string =
        (UpiCuGetErrorStringFn)gpu_sym(lib, "cuGetErrorString");
    if (!cu_init || !get_count || !get_device || !retain || !set_current ||
        !load_data || !get_function || !mem_alloc || !mem_free ||
        !memcpy_htod || !memcpy_dtoh || !launch || !synchronize)
        return 0;
    if (cu_init(0) != 0) return 0;
    int count = 0;
    if (get_count(&count) != 0 || count < 1) return 0;
    UpiCuDevice device = 0;
    if (get_device(&device, 0) != 0) return 0;
    if (retain(&upi_gpu.ctx, device) != 0) return 0;
    if (set_current(upi_gpu.ctx) != 0) return 0;
    if (load_data(&upi_gpu.module, upi_gpu_ptx) != 0) return 0;
    if (get_function(&upi_gpu.fn_add, upi_gpu.module, "gpu_add") != 0 ||
        get_function(&upi_gpu.fn_mul, upi_gpu.module, "gpu_mul") != 0 ||
        get_function(&upi_gpu.fn_relu, upi_gpu.module, "gpu_relu") != 0 ||
        get_function(&upi_gpu.fn_sum, upi_gpu.module, "gpu_sum") != 0 ||
        get_function(&upi_gpu.fn_dot, upi_gpu.module, "gpu_dot") != 0 ||
        get_function(&upi_gpu.fn_matmul, upi_gpu.module, "gpu_matmul") != 0)
        return 0;
    upi_gpu.lib = lib;
    upi_gpu.ctx_set_current = set_current;
    upi_gpu.mem_alloc = mem_alloc;
    upi_gpu.mem_free = mem_free;
    upi_gpu.memcpy_htod = memcpy_htod;
    upi_gpu.memcpy_dtoh = memcpy_dtoh;
    upi_gpu.launch = launch;
    upi_gpu.synchronize = synchronize;
    upi_gpu.error_string = error_string;
    if (get_name) get_name(upi_gpu.name, sizeof(upi_gpu.name), device);
    if (total_mem) total_mem(&upi_gpu.total_mem, device);
    if (get_attr) {
        /* CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR/MINOR */
        get_attr(&upi_gpu.major, 75, device);
        get_attr(&upi_gpu.minor, 76, device);
    }
    upi_gpu.ok = 1;
    return 1;
}
#endif /* UPI_HAVE_GPU */

static int gpu_available(void) {
#ifdef UPI_HAVE_GPU
    pthread_mutex_lock(&upi_gpu_lock);
    int ok = gpu_init_locked();
    pthread_mutex_unlock(&upi_gpu_lock);
    return ok;
#else
    return 0;
#endif
}

/* Small inputs stay on the CPU: copying to the GPU would cost more
 * than the arithmetic. UPI_GPU=1 overrides the threshold.
 * Thresholds come from the T4 measurements in
 * benchmarks/gpu/gpu_report.md: matmul wins on the GPU from about
 * 128x128, while element-wise ops are dominated by list conversion
 * and transfer at every size measured, so their automatic threshold
 * is high and the CPU path serves ordinary sizes. */
static int gpu_should_use(size_t work, size_t threshold) {
    const char *env = getenv("UPI_GPU");
    if (env && (!strcmp(env, "0") || !strcmp(env, "cpu"))) return 0;
    if (!gpu_available()) return 0;
    if (env && (!strcmp(env, "1") || !strcmp(env, "cuda"))) return 1;
    return work >= threshold;
}
#define GPU_ELEMENTWISE_THRESHOLD ((size_t)1 << 22)
#define GPU_MATMUL_THRESHOLD ((size_t)128 * 128 * 128)

static float *gpu_numbers(Value v, const char *what, size_t *n_out) {
    if (v_kind(v) != VK_LIST) die(what);
    size_t n = (size_t)v_list(v)->n;
    float *out = malloc((n ? n : 1) * sizeof(float));
    if (!out) die("out of memory");
    for (size_t i = 0; i < n; i++) {
        Value item = v_list(v)->items[i];
        if (v_kind(item) != VK_NUM) {
            free(out);
            die("gpu lists must contain only numbers");
        }
        out[i] = (float)v_num(item);
    }
    *n_out = n;
    return out;
}

static Value gpu_list_from(const float *data, size_t n) {
    Value out = make_list();
    for (size_t i = 0; i < n; i++) {
        Value item = make_num((double)data[i]);
        list_push(v_list(out), item);
        free_value(item);
    }
    return out;
}

#ifdef UPI_HAVE_GPU
static void gpu_die(UpiCuResult result, const char *what) {
    const char *text = NULL;
    if (upi_gpu.error_string) upi_gpu.error_string(result, &text);
    char buf[512];
    snprintf(buf, sizeof(buf), "gpu %s failed: %s (%d)", what,
             text ? text : "CUDA error", result);
    die(buf);
}

#define GPU_CHECK(call, what)                                                  \
    do {                                                                       \
        UpiCuResult result_ = (call);                                          \
        if (result_ != 0) {                                                    \
            if (d_a) upi_gpu.mem_free(d_a);                                    \
            if (d_b) upi_gpu.mem_free(d_b);                                    \
            if (d_out) upi_gpu.mem_free(d_out);                                \
            pthread_mutex_unlock(&upi_gpu_lock);                               \
            gpu_die(result_, what);                                            \
        }                                                                      \
    } while (0)

/* Run one kernel over float buffers. b may be NULL (unary/reduction);
 * out_n is the element count copied back. Caller holds no lock. */
static void gpu_run(UpiCuFunction fn, const float *a, size_t a_n,
                    const float *b, size_t b_n, float *out, size_t out_n,
                    void **params, size_t grid_items) {
    /* UPI_GPU_PROFILE=1 prints upload/kernel/download timings to
     * stderr, so benchmarks can separate transfer from compute. */
    int profile = getenv("UPI_GPU_PROFILE") &&
                  !strcmp(getenv("UPI_GPU_PROFILE"), "1");
    struct timespec t0, t1, t2, t3;
    if (profile) clock_gettime(CLOCK_MONOTONIC, &t0);
    pthread_mutex_lock(&upi_gpu_lock);
    UpiCuDevicePtr d_a = 0, d_b = 0, d_out = 0;
    GPU_CHECK(upi_gpu.ctx_set_current(upi_gpu.ctx), "context");
    GPU_CHECK(upi_gpu.mem_alloc(&d_a, (a_n ? a_n : 1) * sizeof(float)),
              "allocate");
    if (b)
        GPU_CHECK(upi_gpu.mem_alloc(&d_b, (b_n ? b_n : 1) * sizeof(float)),
                  "allocate");
    GPU_CHECK(upi_gpu.mem_alloc(&d_out, (out_n ? out_n : 1) * sizeof(float)),
              "allocate");
    if (a_n)
        GPU_CHECK(upi_gpu.memcpy_htod(d_a, a, a_n * sizeof(float)), "upload");
    if (b && b_n)
        GPU_CHECK(upi_gpu.memcpy_htod(d_b, b, b_n * sizeof(float)), "upload");
    if (out_n == 1 && grid_items > 1) {
        /* Reduction output starts at zero for the atomic adds. */
        float zero = 0;
        GPU_CHECK(upi_gpu.memcpy_htod(d_out, &zero, sizeof(float)), "upload");
    }
    /* Patch the device pointers into the parameter block: params[0]
     * and params[1] point at caller slots for a and b, params[2] at
     * the out slot, in kernel declaration order. Unary kernels pass
     * b as NULL and their out slot is params[1]. */
    *(UpiCuDevicePtr *)params[0] = d_a;
    if (b) {
        *(UpiCuDevicePtr *)params[1] = d_b;
        *(UpiCuDevicePtr *)params[2] = d_out;
    } else {
        *(UpiCuDevicePtr *)params[1] = d_out;
    }
    if (profile) clock_gettime(CLOCK_MONOTONIC, &t1);
    unsigned threads = 256;
    unsigned blocks = (unsigned)((grid_items + threads - 1) / threads);
    if (blocks == 0) blocks = 1;
    GPU_CHECK(upi_gpu.launch(fn, blocks, 1, 1, threads, 1, 1, 0, NULL,
                             params, NULL),
              "launch");
    GPU_CHECK(upi_gpu.synchronize(), "synchronize");
    if (profile) clock_gettime(CLOCK_MONOTONIC, &t2);
    if (out_n)
        GPU_CHECK(upi_gpu.memcpy_dtoh(out, d_out, out_n * sizeof(float)),
                  "download");
    upi_gpu.mem_free(d_a);
    if (d_b) upi_gpu.mem_free(d_b);
    upi_gpu.mem_free(d_out);
    pthread_mutex_unlock(&upi_gpu_lock);
    if (profile) {
        clock_gettime(CLOCK_MONOTONIC, &t3);
        double upload = (t1.tv_sec - t0.tv_sec) * 1e3 +
                        (t1.tv_nsec - t0.tv_nsec) / 1e6;
        double kernel = (t2.tv_sec - t1.tv_sec) * 1e3 +
                        (t2.tv_nsec - t1.tv_nsec) / 1e6;
        double download = (t3.tv_sec - t2.tv_sec) * 1e3 +
                          (t3.tv_nsec - t2.tv_nsec) / 1e6;
        fprintf(stderr,
                "gpu profile: upload %.3f ms, kernel %.3f ms, "
                "download %.3f ms, total %.3f ms\n",
                upload, kernel, download, upload + kernel + download);
    }
}
#undef GPU_CHECK
#endif /* UPI_HAVE_GPU */

static Value eval_gpu_builtin(const char *name, Value *args, int nargs) {
    (void)nargs;
    if (!strcmp(name, "gpuavailable")) return make_num(gpu_available());
    if (!strcmp(name, "gpuinfo")) {
        int available = gpu_available();
        Value out = make_record();
        Value item;
        item = make_num(available);
        record_set(v_rec(out), "available", item); free_value(item);
        item = make_str(available ? "cuda" : "cpu");
        record_set(v_rec(out), "backend", item); free_value(item);
#ifdef UPI_HAVE_GPU
        item = make_str(available ? upi_gpu.name : "");
        record_set(v_rec(out), "name", item); free_value(item);
        item = make_num(available
                            ? (double)(upi_gpu.total_mem / (1024 * 1024))
                            : 0);
        record_set(v_rec(out), "memory_mb", item); free_value(item);
        item = make_num(available ? upi_gpu.major : 0);
        record_set(v_rec(out), "major", item); free_value(item);
        item = make_num(available ? upi_gpu.minor : 0);
        record_set(v_rec(out), "minor", item); free_value(item);
#else
        item = make_str("");
        record_set(v_rec(out), "name", item); free_value(item);
        item = make_num(0);
        record_set(v_rec(out), "memory_mb", item); free_value(item);
        item = make_num(0);
        record_set(v_rec(out), "major", item); free_value(item);
        item = make_num(0);
        record_set(v_rec(out), "minor", item); free_value(item);
#endif
        return out;
    }
    if (!strcmp(name, "gpuadd") || !strcmp(name, "gpumultiply") ||
        !strcmp(name, "gpudot")) {
        size_t a_n = 0, b_n = 0;
        float *a = gpu_numbers(args[0], "gpu add/multiply/dot needs two lists of numbers", &a_n);
        float *b = gpu_numbers(args[1], "gpu add/multiply/dot needs two lists of numbers", &b_n);
        if (a_n != b_n) {
            free(a); free(b);
            die("gpu lists must have the same length");
        }
        int is_dot = !strcmp(name, "gpudot");
        size_t out_n = is_dot ? 1 : a_n;
        float *out = malloc((out_n ? out_n : 1) * sizeof(float));
        if (!out) die("out of memory");
        int done = 0;
#ifdef UPI_HAVE_GPU
        if (a_n > 0 && gpu_should_use(a_n, GPU_ELEMENTWISE_THRESHOLD)) {
            UpiCuDevicePtr d_a = 0, d_b = 0, d_out = 0;
            unsigned n32 = (unsigned)a_n;
            void *params[] = {&d_a, &d_b, &d_out, &n32};
            UpiCuFunction fn = is_dot ? upi_gpu.fn_dot
                               : !strcmp(name, "gpuadd") ? upi_gpu.fn_add
                                                         : upi_gpu.fn_mul;
            gpu_run(fn, a, a_n, b, b_n, out, out_n, params, a_n);
            done = 1;
        }
#endif
        if (!done) {
            if (is_dot) {
                float total = 0;
                for (size_t i = 0; i < a_n; i++) total += a[i] * b[i];
                out[0] = total;
            } else if (!strcmp(name, "gpuadd")) {
                for (size_t i = 0; i < a_n; i++) out[i] = a[i] + b[i];
            } else {
                for (size_t i = 0; i < a_n; i++) out[i] = a[i] * b[i];
            }
        }
        Value result = is_dot ? make_num((double)out[0])
                              : gpu_list_from(out, out_n);
        free(a); free(b); free(out);
        free_value(args[0]); free_value(args[1]);
        return result;
    }
    if (!strcmp(name, "gpusum") || !strcmp(name, "gpurelu")) {
        size_t a_n = 0;
        float *a = gpu_numbers(args[0], "gpu sum/relu needs a list of numbers", &a_n);
        int is_sum = !strcmp(name, "gpusum");
        size_t out_n = is_sum ? 1 : a_n;
        float *out = malloc((out_n ? out_n : 1) * sizeof(float));
        if (!out) die("out of memory");
        int done = 0;
#ifdef UPI_HAVE_GPU
        if (a_n > 0 && gpu_should_use(a_n, GPU_ELEMENTWISE_THRESHOLD)) {
            UpiCuDevicePtr d_a = 0, d_out = 0;
            unsigned n32 = (unsigned)a_n;
            void *params[] = {&d_a, &d_out, &n32};
            gpu_run(is_sum ? upi_gpu.fn_sum : upi_gpu.fn_relu,
                    a, a_n, NULL, 0, out, out_n, params, a_n);
            done = 1;
        }
#endif
        if (!done) {
            if (is_sum) {
                float total = 0;
                for (size_t i = 0; i < a_n; i++) total += a[i];
                out[0] = total;
            } else {
                for (size_t i = 0; i < a_n; i++)
                    out[i] = a[i] > 0 ? a[i] : 0;
            }
        }
        Value result = is_sum ? make_num((double)out[0])
                              : gpu_list_from(out, out_n);
        free(a); free(out);
        free_value(args[0]);
        return result;
    }
    if (!strcmp(name, "gpumatmul")) {
        /* a is m x k, b is k x n, both lists of row lists. */
        if (v_kind(args[0]) != VK_LIST || v_kind(args[1]) != VK_LIST)
            die("gpu matmul needs two lists of row lists");
        size_t m = (size_t)v_list(args[0])->n;
        size_t k_rows = (size_t)v_list(args[1])->n;
        if (m == 0 || k_rows == 0)
            die("gpu matmul needs non-empty matrices");
        size_t k = 0, n = 0;
        float *a = NULL, *b = NULL;
        for (int side = 0; side < 2; side++) {
            Value matrix = args[side];
            size_t rows = (size_t)v_list(matrix)->n;
            size_t cols = 0;
            float *flat = NULL;
            for (size_t r = 0; r < rows; r++) {
                size_t row_n = 0;
                float *row = gpu_numbers(v_list(matrix)->items[r],
                                         "gpu matmul rows must be lists of numbers",
                                         &row_n);
                if (r == 0) {
                    cols = row_n;
                    if (cols == 0) die("gpu matmul needs non-empty matrices");
                    flat = malloc(rows * cols * sizeof(float));
                    if (!flat) die("out of memory");
                } else if (row_n != cols) {
                    free(row); free(flat);
                    die("gpu matmul rows must all have the same length");
                }
                memcpy(flat + r * cols, row, cols * sizeof(float));
                free(row);
            }
            if (side == 0) { a = flat; k = cols; }
            else { b = flat; n = cols; }
        }
        if (k != k_rows) {
            free(a); free(b);
            die("gpu matmul inner dimensions must match");
        }
        size_t out_n = m * n;
        float *out = malloc(out_n * sizeof(float));
        if (!out) die("out of memory");
        int done = 0;
#ifdef UPI_HAVE_GPU
        if (gpu_should_use(m * k * n, GPU_MATMUL_THRESHOLD)) {
            UpiCuDevicePtr d_a = 0, d_b = 0, d_out = 0;
            unsigned m32 = (unsigned)m, k32 = (unsigned)k, n32 = (unsigned)n;
            void *params[] = {&d_a, &d_b, &d_out, &m32, &k32, &n32};
            gpu_run(upi_gpu.fn_matmul, a, m * k, b, k * n, out, out_n,
                    params, out_n);
            done = 1;
        }
#endif
        if (!done) {
            for (size_t r = 0; r < m; r++)
                for (size_t c = 0; c < n; c++) {
                    float total = 0;
                    for (size_t i = 0; i < k; i++)
                        total += a[r * k + i] * b[i * n + c];
                    out[r * n + c] = total;
                }
        }
        Value result = make_list();
        for (size_t r = 0; r < m; r++) {
            Value row = gpu_list_from(out + r * n, n);
            list_push(v_list(result), row);
            free_value(row);
        }
        free(a); free(b); free(out);
        free_value(args[0]); free_value(args[1]);
        return result;
    }
    dief("unknown builtin", name);
    return make_num(0);
}

/* Builtin logic on already-evaluated arguments. Consumes (frees) every
 * argument. aux carries the seconds factor for "between". The tree
 * executor and the bytecode VM both call this, so builtin semantics
 * cannot drift between them. */
static Value eval_builtin_values(const char *name, Value *args, int nargs,
                                 double aux) {
    (void)nargs;
    if (!strncmp(name, "gpu", 3)) return eval_gpu_builtin(name, args, nargs);
    if (!strcmp(name, "arguments")) {
        Value out = make_list();
        for (int i = 0; i < n_prog_args; i++) {
            Value item = make_str(prog_args[i]);
            list_push(v_list(out), item);
            free_value(item);
        }
        return out;
    }
    if (!strcmp(name, "now") || !strcmp(name, "today")) {
        time_t current = time(NULL);
        if (current == (time_t)-1) die("cannot read the current time");
        double seconds = (double)current;
        if (!strcmp(name, "today"))
            seconds = floor(seconds / 86400.0) * 86400.0;
        return make_time(seconds);
    }
    if (!strcmp(name, "date") || !strcmp(name, "moment")) {
        Value v = args[0];
        const char *text = need_text(&v, "date/moment needs text like \"2026-12-28\"");
        Value result = parse_date_text(text, !strcmp(name, "moment"));
        free_value(v);
        return result;
    }
    if (!strcmp(name, "momenttimestamp")) {
        Value v = args[0];
        if ((v_kind(v) == VK_STR) || (v_kind(v) == VK_LIST) || (v_kind(v) == VK_RECORD) || (v_kind(v) == VK_NULL) || (v_kind(v) == VK_TIME))
            die("moment at timestamp needs a number of seconds");
        return make_time(v_num(v));
    }
    if (!strcmp(name, "year") || !strcmp(name, "month") ||
        !strcmp(name, "day") || !strcmp(name, "hour") ||
        !strcmp(name, "minute") || !strcmp(name, "second") ||
        !strcmp(name, "weekday") || !strcmp(name, "monthname") ||
        !strcmp(name, "timestamp") || !strcmp(name, "datetext") ||
        !strcmp(name, "timetext")) {
        Value v = args[0];
        need_time(&v, "that needs a date/time, like date \"2026-12-28\"");
        DateParts t = time_parts(v_num(v));
        char out[64];
        Value result;
        if (!strcmp(name, "year")) result = make_num(t.year);
        else if (!strcmp(name, "month")) result = make_num(t.month);
        else if (!strcmp(name, "day")) result = make_num(t.day);
        else if (!strcmp(name, "hour")) result = make_num(t.hour);
        else if (!strcmp(name, "minute")) result = make_num(t.minute);
        else if (!strcmp(name, "second")) result = make_num(t.second);
        else if (!strcmp(name, "timestamp")) result = make_num(v_num(v));
        else if (!strcmp(name, "weekday")) {
            static const char *names[] = {"Sunday","Monday","Tuesday",
                "Wednesday","Thursday","Friday","Saturday"};
            result = make_str(names[t.weekday]);
        } else if (!strcmp(name, "monthname")) {
            static const char *names[] = {"January","February","March",
                "April","May","June","July","August","September",
                "October","November","December"};
            result = make_str(names[t.month - 1]);
        } else if (!strcmp(name, "datetext")) {
            snprintf(out, sizeof(out), "%04d-%02d-%02d",
                     t.year, t.month, t.day);
            result = make_str(out);
        } else {
            snprintf(out, sizeof(out), "%02d:%02d:%02d",
                     t.hour, t.minute, t.second);
            result = make_str(out);
        }
        free_value(v);
        return result;
    }
    if (!strcmp(name, "between")) {
        Value a = args[0];
        Value b = args[1];
        need_time(&a, "between needs two dates/times");
        need_time(&b, "between needs two dates/times");
        double factor = aux;
        double result = (v_num(b) - v_num(a)) / factor;
        free_value(a);
        free_value(b);
        return make_num(result);
    }
    if (!strcmp(name, "httpget") || !strcmp(name, "httppost") ||
        !strcmp(name, "httppostjson")) {
        Value urlv = args[0];
        const char *url_copy = need_text(&urlv, "http url needs text");
        Value result;
        if (!strcmp(name, "httpget")) {
            result = http_request("GET", url_copy, NULL, 0, NULL, args[1]);
            free_value(args[1]);
        } else if (!strcmp(name, "httppost")) {
            Value bodyv = args[1];
            const char *body = need_text(&bodyv,
                "http post body needs text; use http post json to send a record");
            result = http_request("POST", url_copy, body, strlen(body),
                                  "text/plain; charset=utf-8", args[2]);
            free_value(bodyv);
            free_value(args[2]);
        } else {
            StrBuf b = { NULL, 0, 0 };
            value_repr(&args[1], &b, 0);
            if (b.len > MAX_HTTP_REQUEST_BODY) {
                free(b.buf);
                die("http post json body too long");
            }
            result = http_request("POST", url_copy, b.buf, b.len,
                                  "application/json", args[2]);
            free(b.buf);
            free_value(args[1]);
            free_value(args[2]);
        }
        free_value(urlv);
        return result;
    }
    if (!strcmp(name, "numberof")) {
        Value v = args[0];
        if (v_kind(v) == VK_NUM) return v;
        const char *t = need_text(&v, "number of needs text, like number of \"42\"");
        while (isspace((unsigned char)*t)) t++;
        char *end;
        errno = 0;
        double num = strtod(t, &end);
        while (isspace((unsigned char)*end)) end++;
        if (end == t || *end || errno == ERANGE || !isfinite(num) ||
            (num == floor(num) && fabs(num) > MAX_SAFE_INTEGER)) {
            free_value(v);
            die("that text is not a number");
        }
        free_value(v);
        return make_num(num);
    }
    if (!strcmp(name, "textof")) {
        Value v = args[0];
        char *text = value_to_text(&v);
        Value result = make_str(text);
        free(text);
        free_value(v);
        return result;
    }
    if (!strcmp(name, "substring")) {
        Value v = args[0];
        const char *t = need_text(&v, "substring needs text");
        size_t len = strlen(t);
        int from = need_index(&args[1], (int)len, "substring from");
        int to = need_index(&args[2], (int)len, "substring to");
        if (to < from) die("substring to must not be before from");
        Value result = make_str_len(t + from, (size_t)(to - from + 1));
        free_value(v);
        free_value(args[1]);
        free_value(args[2]);
        return result;
    }
    if (!strcmp(name, "parsejson")) {
        Value v = args[0];
        const char *text = need_text(&v, "parse json needs text");
        Value result = parse_json_text(text);
        free_value(v);
        return result;
    }
    if (!strcmp(name, "json")) {
        Value v = args[0];
        StrBuf b = { NULL, 0, 0 };
        value_repr(&v, &b, 0);
        free_value(v);
        if (!b.buf) { b.buf = strdup(""); if (!b.buf) die("out of memory"); }
        Value result = make_str(b.buf);
        free(b.buf);
        return result;
    }
    if (!strcmp(name, "field")) {
        Value keyv = args[0];
        Value v = args[1];
        const char *key = need_text(&keyv, "field name needs text");
        if (!(v_kind(v) == VK_RECORD)) die("field needs a record");
        int at = record_find(v_rec(v), key);
        if (at < 0) {
            char buf[512];
            snprintf(buf, sizeof(buf), "record has no field '%s'", key);
            die(buf);
        }
        Value result = clone_value(v_rec(v)->items[at]);
        free_value(keyv);
        free_value(v);
        return result;
    }
    if (!strcmp(name, "length") || !strcmp(name, "first") ||
        !strcmp(name, "last") || !strcmp(name, "uppercase") ||
        !strcmp(name, "lowercase") || !strcmp(name, "fields")) {
        Value v = args[0];
        Value result;
        if (!strcmp(name, "fields")) {
            if (!(v_kind(v) == VK_RECORD)) die("fields needs a record");
            result = make_list();
            for (int i = 0; i < v_rec(v)->n; i++) {
                Value key = make_str(v_rec(v)->keys[i]);
                list_push(v_list(result), key);
                free_value(key);
            }
        } else if (!strcmp(name, "length")) {
            if ((v_kind(v) == VK_LIST)) result = make_num(v_list(v)->n);
            else if ((v_kind(v) == VK_RECORD)) result = make_num(v_rec(v)->n);
            else if ((v_kind(v) == VK_STR)) result = make_num((double)strlen(v_str(v)));
            else die("length needs a list, record, or text");
        } else if (!strcmp(name, "uppercase") || !strcmp(name, "lowercase")) {
            const char *t = need_text(&v, "uppercase/lowercase needs text");
            char *out = strdup(t);
            if (!out) die("out of memory");
            for (size_t i = 0; out[i]; i++)
                out[i] = !strcmp(name, "uppercase")
                    ? (char)toupper((unsigned char)out[i])
                    : (char)tolower((unsigned char)out[i]);
            result = make_str(out);
            free(out);
        } else {
            int last = !strcmp(name, "last");
            if ((v_kind(v) == VK_LIST)) {
                if (v_list(v)->n == 0) die("first/last of an empty list");
                result = clone_value(v_list(v)->items[last ? v_list(v)->n - 1 : 0]);
            } else if ((v_kind(v) == VK_STR)) {
                size_t len = strlen(v_str(v));
                if (len == 0) die("first/last of empty text");
                char out[2] = { v_str(v)[last ? len - 1 : 0], 0 };
                result = make_str(out);
            } else die("first/last needs a list or text; use field ... of ... for a record");
        }
        free_value(v);
        return result;
    }
    if (!strcmp(name, "item")) {
        Value idx = args[0];
        Value v = args[1];
        Value result;
        if ((v_kind(v) == VK_LIST))
            result = clone_value(v_list(v)->items[need_index(&idx, v_list(v)->n, "item")]);
        else if ((v_kind(v) == VK_STR)) {
            int i = need_index(&idx, (int)strlen(v_str(v)), "item");
            char out[2] = { v_str(v)[i], 0 };
            result = make_str(out);
        } else die("item needs a list or text; use field ... of ... for a record");
        free_value(idx);
        free_value(v);
        return result;
    }
    if (!strcmp(name, "byte")) {
        Value idx = args[0];
        Value v = args[1];
        const char *t = need_text(&v, "byte needs text");
        int i = need_index(&idx, (int)strlen(t), "byte");
        Value result = make_num((double)(unsigned char)t[i]);
        free_value(idx);
        free_value(v);
        return result;
    }
    if (!strcmp(name, "trim")) {
        Value v = args[0];
        const char *t = need_text(&v, "trim needs text");
        while (isspace((unsigned char)*t)) t++;
        size_t len = strlen(t);
        while (len > 0 && isspace((unsigned char)t[len - 1])) len--;
        Value result = make_str_len(t, len);
        free_value(v);
        return result;
    }
    if (!strcmp(name, "split")) {
        Value v = args[0];
        Value sepv = args[1];
        const char *t = need_text(&v, "split needs text");
        const char *sep = need_text(&sepv, "split separator needs text");
        if (!sep[0]) die("split separator cannot be empty");
        Value out = make_list();
        const char *cur = t;
        for (;;) {
            const char *hit = strstr(cur, sep);
            size_t len = hit ? (size_t)(hit - cur) : strlen(cur);
            Value piece_value = make_str_len(cur, len);
            list_push(v_list(out), piece_value);
            free_value(piece_value);
            if (!hit) break;
            cur = hit + strlen(sep);
        }
        free_value(v);
        free_value(sepv);
        return out;
    }
    if (!strcmp(name, "join")) {
        Value v = args[0];
        Value sepv = args[1];
        if (!(v_kind(v) == VK_LIST)) die("join needs a list");
        const char *sep = need_text(&sepv, "join separator needs text");
        StrBuf out = { NULL, 0, 0 };
        for (int i = 0; i < v_list(v)->n; i++) {
            char *item = value_to_text(&v_list(v)->items[i]);
            if (i) sb_puts(&out, sep);
            sb_puts(&out, item);
            free(item);
        }
        Value result = make_str(out.buf ? out.buf : "");
        free(out.buf);
        free_value(v);
        free_value(sepv);
        return result;
    }
    if (!strcmp(name, "find") || !strcmp(name, "findall")) {
        Value patv = args[0];
        Value textv = args[1];
        const char *pat = need_text(&patv, "find needs a regex pattern as text");
        const char *text = need_text(&textv, "find needs text");
        Value result;
        if (!strcmp(name, "find")) {
            UpiRxMatch m;
            if (upi_rx_search(pat, text, 0, &m))
                result = make_str_len(m.start, (size_t)(m.end - m.start));
            else
                result = make_null();
        } else {
            result = make_list();
            const char *cursor = text;
            int guard = 0;
            for (;;) {
                if (++guard > 100000) die("regex took too long");
                UpiRxMatch m;
                if (!upi_rx_search(pat, cursor, 0, &m)) break;
                if (m.end > m.start) {
                    Value item = make_str_len(m.start, (size_t)(m.end - m.start));
                    list_push(v_list(result), item);
                    free_value(item);
                    cursor = m.end;
                } else if (m.end < text + strlen(text)) {
                    cursor = m.end + 1;
                } else break;
            }
        }
        free_value(patv);
        free_value(textv);
        return result;
    }
    if (!strcmp(name, "extract")) {
        Value patv = args[0];
        Value textv = args[1];
        const char *pat = need_text(&patv, "extract needs a regex pattern as text");
        const char *text = need_text(&textv, "extract needs text");
        UpiRxMatch m;
        Value result;
        if (!upi_rx_search(pat, text, 0, &m)) {
            result = make_null();
        } else {
            result = make_record();
            Value match = make_str_len(m.start, (size_t)(m.end - m.start));
            record_set(v_rec(result), "match", match);
            free_value(match);
            Value groups = make_list();
            for (int i = 1; i <= m.ncaps; i++) {
                Value g;
                if (m.cap_s[i] && m.cap_e[i])
                    g = make_str_len(m.cap_s[i], (size_t)(m.cap_e[i] - m.cap_s[i]));
                else
                    g = make_null();
                list_push(v_list(groups), g);
                free_value(g);
            }
            record_set_owned(v_rec(result), "groups", groups);
        }
        free_value(patv);
        free_value(textv);
        return result;
    }
    if (!strcmp(name, "replacematching")) {
        Value patv = args[0];
        Value replv = args[1];
        Value textv = args[2];
        const char *pat = need_text(&patv, "replace matching needs a regex pattern as text");
        const char *repl = need_text(&replv, "replace matching needs replacement text");
        const char *text = need_text(&textv, "replace matching needs text");
        char *out = upi_rx_replace(pat, repl, text, SIZE_MAX);
        Value result = make_str(out);
        free(out);
        (void)upi_rx_dup_range;
        free_value(patv);
        free_value(replv);
        free_value(textv);
        return result;
    }
    if (!strcmp(name, "replace")) {
        Value oldv = args[0];
        Value newv = args[1];
        Value v = args[2];
        const char *old = need_text(&oldv, "replace needs text");
        const char *newt = need_text(&newv, "replace needs text");
        const char *t = need_text(&v, "replace needs text");
        if (!old[0]) die("replace cannot search for empty text");
        StrBuf out = { NULL, 0, 0 };
        const char *cur = t;
        for (;;) {
            const char *hit = strstr(cur, old);
            size_t len = hit ? (size_t)(hit - cur) : strlen(cur);
            sb_putn(&out, cur, len);
            if (!hit) break;
            sb_puts(&out, newt);
            cur = hit + strlen(old);
        }
        Value result = make_str(out.buf ? out.buf : "");
        free(out.buf);
        free_value(oldv);
        free_value(newv);
        free_value(v);
        return result;
    }
    if (!strcmp(name, "read") || !strcmp(name, "readlines")) {
        Value pathv = args[0];
        const char *path = need_text(&pathv, "file path needs text");
        FILE *f = fopen(path, "r");
        if (!f) dief("cannot open file for reading:", path);
        free_value(pathv);
        if (!strcmp(name, "readlines")) {
            Value out = make_list();
            size_t cap = 256, len = 0;
            char *buf = malloc(cap);
            if (!buf) die("out of memory");
            int c;
            while ((c = fgetc(f)) != EOF) {
                if (len + 2 > cap) {
                    cap *= 2;
                    char *grown = realloc(buf, cap);
                    if (!grown) die("out of memory");
                    buf = grown;
                }
                if (c == '\n') {
                    if (len > 0 && buf[len - 1] == '\r') len--;
                    buf[len] = 0;
                    Value line_value = make_str(buf);
                    list_push(v_list(out), line_value);
                    free_value(line_value);
                    len = 0;
                    continue;
                }
                buf[len++] = (char)c;
            }
            if (len > 0) {
                if (buf[len - 1] == '\r') len--;
                buf[len] = 0;
                Value line_value = make_str(buf);
                list_push(v_list(out), line_value);
                free_value(line_value);
            }
            free(buf);
            fclose(f);
            return out;
        }
        size_t cap = 4096, len = 0;
        char *buf = malloc(cap);
        if (!buf) die("out of memory");
        for (;;) {
            if (len + 4096 + 1 > cap) {
                cap *= 2;
                char *grown = realloc(buf, cap);
                if (!grown) die("out of memory");
                buf = grown;
            }
            size_t n = fread(buf + len, 1, 4096, f);
            len += n;
            if (n < 4096) break;
        }
        fclose(f);
        buf[len] = 0;
        Value result = make_str_len(buf, len);
        free(buf);
        return result;
    }
    if (!strcmp(name, "fileexists")) {
        Value pathv = args[0];
        const char *path = need_text(&pathv, "file path needs text");
        int exists = access(path, F_OK) == 0;
        free_value(pathv);
        return make_num(exists);
    }
    if (!strcmp(name, "httpgetall") || !strcmp(name, "starthttpget") ||
        !strcmp(name, "finish")) {
        return eval_async_builtin(name, args, nargs);
    }
    dief("unknown builtin", name);
    return make_num(0);
}

/* Tree-executor adapter: evaluate the argument expressions in the same
 * order the VM compiles them, then run the shared builtin logic. */
static Value eval_builtin(Expr *e) {
    Value args[3];
    int nargs = 0;
    double aux = 0;
    if (!strcmp(e->text, "between")) {
        aux = time_unit_seconds(e->children[0]->text);
        args[0] = eval_expr(e->children[1]);
        args[1] = eval_expr(e->children[2]);
        nargs = 2;
    } else {
        for (int i = 0; i < e->nchildren; i++)
            args[nargs++] = eval_expr(e->children[i]);
    }
    return eval_builtin_values(e->text, args, nargs, aux);
}

/* contains / starts with / ends with, shared by tree executor and VM.
 * Does not consume a or b. */
static Value binary_special(const char *op, Value a, Value b) {
    if (!strcmp(op, "matches")) {
        const char *text = need_text((Value *)&a, "matches needs text on the left");
        const char *pat = need_text((Value *)&b, "matches needs a regex pattern as text");
        UpiRxMatch m;
        return make_num(upi_rx_search(pat, text, 1, &m) ? 1 : 0);
    }
    if (!strcmp(op, "contains")) {
        int found = 0;
        if ((v_kind(a) == VK_LIST)) {
            for (int i = 0; i < v_list(a)->n && !found; i++)
                found = values_equal(v_list(a)->items[i], b);
        } else if ((v_kind(a) == VK_RECORD) && (v_kind(b) == VK_STR)) {
            found = record_find(v_rec(a), v_str(b)) >= 0;
        } else if ((v_kind(a) == VK_STR) && (v_kind(b) == VK_STR)) {
            found = strstr(v_str(a), v_str(b)) != NULL;
        } else die("contains needs a list, a record and a field name, or text containing text");
        return make_num(found);
    }
    if (!(v_kind(a) == VK_STR) || !(v_kind(b) == VK_STR)) die("starts/ends with needs text");
    size_t al = strlen(v_str(a)), bl = strlen(v_str(b));
    int ok = bl <= al && (!strcmp(op, "starts")
        ? !strncmp(v_str(a), v_str(b), bl)
        : !strcmp(v_str(a) + al - bl, v_str(b)));
    return make_num(ok);
}

static Value eval_expr(Expr *e) {
    if (e->col > 0) cur_col = e->col;
    switch (e->kind) {
    case E_NUM:
        return make_num(e->num);
    case E_STR:
        return make_str(e->text);
    case E_VAR: {
        Var *v = find_var(e->text);
        if (!v) dief("unknown name", e->text);
        return clone_value(v->value);
    }
    case E_LIST: {
        Value out = make_list();
        for (int i = 0; i < e->nchildren; i++) {
            Value item = eval_expr(e->children[i]);
            list_push(v_list(out), item);
            free_value(item);
        }
        return out;
    }
    case E_RECORD: {
        Value out = make_record();
        for (int i = 0; i + 1 < e->nchildren; i += 2) {
            Value item = eval_expr(e->children[i + 1]);
            record_set(v_rec(out), e->children[i]->text, item);
            free_value(item);
        }
        return out;
    }
    case E_NULL:
        return make_null();
    case E_CALL: {
        Func *f = find_func(e->text);
        if (!f || !f->defined) dief("unknown name", e->text);
        Value *args = malloc(sizeof(Value) * (e->nchildren > 0 ? e->nchildren : 1));
        if (!args) die("out of memory");
        for (int i = 0; i < e->nchildren; i++)
            args[i] = eval_expr(e->children[i]);
        Value result = call_function(f, args, e->nchildren);
        for (int i = 0; i < e->nchildren; i++) free_value(args[i]);
        free(args);
        return result;
    }
    case E_UNARY: {
        Value v = eval_expr(e->left);
        Value result;
        if (!strcmp(e->text, "-")) {
            if ((v_kind(v) == VK_STR) || (v_kind(v) == VK_LIST) || (v_kind(v) == VK_RECORD) || (v_kind(v) == VK_NULL) || (v_kind(v) == VK_TIME))
                die("cannot negate text, a list, a record, a date/time, or nothing");
            result = make_num(-v_num(v));
        } else if (!strcmp(e->text, "+")) {
            if ((v_kind(v) == VK_STR) || (v_kind(v) == VK_LIST) || (v_kind(v) == VK_RECORD) || (v_kind(v) == VK_NULL) || (v_kind(v) == VK_TIME))
                die("unary + needs a number");
            result = make_num(v_num(v));
        } else { /* not */
            result = make_num(!truthy(&v));
        }
        free_value(v);
        return result;
    }
    case E_BINARY: {
        if (!strcmp(e->text, "and") || !strcmp(e->text, "or")) {
            Value a = eval_expr(e->left);
            int left = truthy(&a);
            free_value(a);
            if (!strcmp(e->text, "and") && !left) return make_num(0);
            if (!strcmp(e->text, "or") && left) return make_num(1);
            Value b = eval_expr(e->right);
            int right = truthy(&b);
            free_value(b);
            return make_num(right);
        }
        Value a = eval_expr(e->left);
        Value b = eval_expr(e->right);
        Value result;
        if (!strcmp(e->text, "contains") || !strcmp(e->text, "starts") ||
            !strcmp(e->text, "ends") || !strcmp(e->text, "matches"))
            result = binary_special(e->text, a, b);
        else
            result = apply_op(e->text, a, b);
        free_value(a);
        free_value(b);
        return result;
    }
    case E_BUILTIN:
        return eval_builtin(e);
    }
    die("bad expression");
    return make_num(0);
}

/* ---- statement AST ----
 * The whole program is parsed into a tree of Stmt nodes before anything
 * executes: blocks come from indentation depth, blank lines and comment
 * lines never end a block, and every expression inside a statement is an
 * Expr AST. Execution walks this tree; it never re-reads source lines.
 */
typedef enum {
    S_LET, S_ASK, S_SHOW, S_ADD, S_REMOVE, S_SET, S_SET_FIELD,
    S_REMOVE_FIELD, S_WRITE, S_GIVE, S_EXIT, S_GLOBAL,
    S_FUNC, S_WHEN, S_REPEAT, S_WHILE, S_FOR, S_EXPR, S_SERVE,
    S_BREAK, S_CONTINUE, S_TRY, S_WAIT
} StmtKind;

struct Stmt {
    StmtKind kind;
    int lineno;
    int file_idx;
    char name[MAX_NAME + 1];
    char params[MAX_PARAMS][MAX_NAME + 1]; /* S_FUNC */
    char param_types[MAX_PARAMS][MAX_TYPE + 1]; /* S_FUNC optional */
    char type_ann[MAX_TYPE + 1];           /* S_LET / S_GLOBAL / S_ASK */
    char ret_type[MAX_TYPE + 1];           /* S_FUNC optional giving TYPE */
    int arity;                             /* S_FUNC */
    int variadic;                          /* S_FUNC */
    int col;                               /* 1-based column of the statement */
    int flag;        /* S_WRITE: append; S_REMOVE: -1 first, -2 last, 0 item */
    Expr *expr;      /* value / condition / count / list / index */
    Expr *expr2;     /* S_SET value, S_WRITE path */
    Expr **exprs;    /* S_SHOW values */
    int nexprs;
    Stmt **body;
    int nbody;
    int capbody;
    Stmt **else_body; /* S_WHEN otherwise */
    int nelse;
    int capelse;
};

static Stmt *new_stmt(StmtKind kind, int lineno) {
    Stmt *s = calloc(1, sizeof(Stmt));
    if (!s) die("out of memory");
    s->kind = kind;
    s->lineno = lineno;
    s->col = cur_col > 0 ? cur_col : 1;
    return s;
}
static void stmt_add(Stmt ***array, int *n, int *cap, Stmt *child) {
    if (*n == *cap) {
        int new_cap = *cap ? *cap * 2 : 8;
        Stmt **grown = realloc(*array, sizeof(Stmt *) * new_cap);
        if (!grown) die("out of memory");
        *array = grown;
        *cap = new_cap;
    }
    (*array)[(*n)++] = child;
}
static void free_stmt(Stmt *s) {
    if (!s) return;
    free_expr(s->expr);
    free_expr(s->expr2);
    for (int i = 0; i < s->nexprs; i++) free_expr(s->exprs[i]);
    free(s->exprs);
    for (int i = 0; i < s->nbody; i++) free_stmt(s->body[i]);
    free(s->body);
    for (int i = 0; i < s->nelse; i++) free_stmt(s->else_body[i]);
    free(s->else_body);
    free(s);
}
static void free_stmts(Stmt **stmts, int nstmts) {
    for (int i = 0; i < nstmts; i++) free_stmt(stmts[i]);
    free(stmts);
}
static int skip_blank(int i, int limit) {
    while (i < limit && lines[i].blank) i++;
    return i;
}
static const char *trimmed(int i) {
    const char *s = lines[i].text;
    while (*s == ' ' || *s == '\t') s++;
    return s;
}
static Parser *line_parser(int i) {
    Parser *p = calloc(1, sizeof(Parser));
    if (!p) die("out of memory");
    cur_line = lines[i].lineno;
    cur_file = source_files[lines[i].file_idx];
    const char *raw = lines[i].text;
    const char *trim = trimmed(i);
    cur_col = (int)(trim - raw) + 1;
    tokenize_at(trim, p, cur_col);
    return p;
}
static void copy_name(char *dst, Parser *p, const char *what) {
    if (peek(p)->kind != T_IDENT) die(what);
    strcpy(dst, next_tok(p)->text);
    if (is_reserved(dst)) dief("reserved word cannot be a name:", dst);
}

/* Optional type annotations (v0.7). Types are sentence-like:
 *   number | text | nothing | date | list | list of TYPE
 *   record | record with NAME as TYPE { and NAME as TYPE }
 * `as` and `giving` are contextual: they are keywords only in
 * annotation position, so they remain usable as names. */
static int is_simple_type_name(const char *s) {
    return !strcmp(s, "number") || !strcmp(s, "text") ||
           !strcmp(s, "nothing") || !strcmp(s, "date") ||
           !strcmp(s, "list") || !strcmp(s, "record");
}
static void type_append(char *dst, const char *src) {
    size_t n = strlen(dst), m = strlen(src);
    if (n + m > MAX_TYPE) die("type annotation too long");
    memcpy(dst + n, src, m + 1);
}
static void parse_type(Parser *p, char *out);
static void parse_type(Parser *p, char *out) {
    out[0] = 0;
    if (peek(p)->kind != T_IDENT) die("expected a type name");
    char name[MAX_NAME + 1];
    strcpy(name, next_tok(p)->text);
    if (!strcmp(name, "list")) {
        strcpy(out, "list");
        if (peek_is(p, T_IDENT, "of")) {
            next_tok(p);
            char inner[MAX_TYPE + 1];
            parse_type(p, inner);
            strcpy(out, "list of ");
            type_append(out, inner);
        }
        return;
    }
    if (!strcmp(name, "record")) {
        strcpy(out, "record");
        if (peek_is(p, T_IDENT, "with")) {
            next_tok(p);
            strcpy(out, "record with");
            for (;;) {
                if (peek(p)->kind != T_IDENT) die("record type needs a field name");
                char field[MAX_NAME + 1];
                strcpy(field, next_tok(p)->text);
                if (!peek_is(p, T_IDENT, "as"))
                    die("record type fields need 'as TYPE'");
                next_tok(p);
                char inner[MAX_TYPE + 1];
                parse_type(p, inner);
                type_append(out, " ");
                type_append(out, field);
                type_append(out, " as ");
                type_append(out, inner);
                if (peek_is(p, T_IDENT, "and")) {
                    next_tok(p);
                    type_append(out, " and");
                    continue;
                }
                break;
            }
        }
        return;
    }
    if (!is_simple_type_name(name)) {
        char buf[160];
        snprintf(buf, sizeof(buf), "unknown type '%s'", name);
        die(buf);
    }
    strcpy(out, name);
}
static void parse_optional_as_type(Parser *p, char *out) {
    out[0] = 0;
    if (!peek_is(p, T_IDENT, "as")) return;
    next_tok(p);
    parse_type(p, out);
}
/* Register every function header before parsing bodies, so a function
 * can call itself and functions defined later in the file. A function
 * only becomes callable when its definition statement executes. */
static void prescan_functions(void) {
    Parser *p = calloc(1, sizeof(Parser));
    if (!p) die("out of memory");
    for (int i = 0; i < nlines; i++) {
        if (lines[i].blank) continue;
        cur_line = lines[i].lineno;
        const char *raw = lines[i].text;
        const char *trim = trimmed(i);
        tokenize_at(trim, p, (int)(trim - raw) + 1);
        if (!peek_is(p, T_IDENT, "to")) continue;
        next_tok(p);
        if (peek(p)->kind != T_IDENT) continue; /* parse will report it */
        char name[MAX_NAME + 1];
        strcpy(name, next_tok(p)->text);
        if (is_reserved(name)) continue;
        char params[MAX_PARAMS][MAX_NAME + 1];
        char param_types[MAX_PARAMS][MAX_TYPE + 1];
        char ret_type[MAX_TYPE + 1];
        int arity = 0;
        int variadic = 0;
        int ok = 1;
        ret_type[0] = 0;
        if (peek(p)->kind != T_COLON && !peek_is(p, T_IDENT, "giving")) {
            for (;;) {
                if (peek_is(p, T_IDENT, "many")) {
                    next_tok(p);
                    variadic = 1;
                }
                if (peek(p)->kind != T_IDENT || arity >= MAX_PARAMS ||
                    is_reserved(peek(p)->text)) {
                    ok = 0;
                    break;
                }
                strcpy(params[arity], next_tok(p)->text);
                parse_optional_as_type(p, param_types[arity]);
                arity++;
                if (variadic) break; /* many ... must be last */
                if (peek_is(p, T_IDENT, "and")) { next_tok(p); continue; }
                break;
            }
        }
        if (ok && peek_is(p, T_IDENT, "giving")) {
            next_tok(p);
            parse_type(p, ret_type);
        }
        if (!ok || peek(p)->kind != T_COLON) continue;
        Func *f = find_func(name);
        if (!f) {
            f = new_func_slot();
            strcpy(f->name, name);
            f->defined = 0;
            f->body = NULL;
            f->nbody = 0;
        }
        f->arity = arity;
        f->variadic = variadic;
        strcpy(f->ret_type, ret_type);
        for (int k = 0; k < arity; k++) {
            strcpy(f->params[k], params[k]);
            strcpy(f->param_types[k], param_types[k]);
        }
    }
    free_parser(p);
}

static void parse_block(int *pos, int end, int parent_indent,
                        Stmt ***out, int *nout);
static Stmt *parse_statement(int *pos, int end) {
    int i = *pos;
    int indent = lines[i].indent;
    Parser *p = line_parser(i);
    if (peek(p)->kind != T_IDENT) die("a line must start with a word");
    char kw[MAX_NAME + 1];
    strcpy(kw, peek(p)->text);
    Stmt *s = NULL;

    if (!strcmp(kw, "let")) {
        s = new_stmt(S_LET, lines[i].lineno);
        next_tok(p);
        copy_name(s->name, p, "let needs a name");
        parse_optional_as_type(p, s->type_ann);
        if (!peek_is(p, T_IDENT, "be")) die("expected 'be' after the name");
        next_tok(p);
        s->expr = parse_expr(p);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "ask")) {
        s = new_stmt(S_ASK, lines[i].lineno);
        next_tok(p);
        copy_name(s->name, p, "ask needs a name");
        parse_optional_as_type(p, s->type_ann);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "show")) {
        s = new_stmt(S_SHOW, lines[i].lineno);
        next_tok(p);
        for (;;) {
            if (s->nexprs >= 64) die("too many values in one show");
            Expr **grown = realloc(s->exprs, sizeof(Expr *) * (s->nexprs + 1));
            if (!grown) die("out of memory");
            s->exprs = grown;
            s->exprs[s->nexprs++] = parse_expr(p);
            if (peek_is(p, T_IDENT, "then")) { next_tok(p); continue; }
            break;
        }
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "add")) {
        s = new_stmt(S_ADD, lines[i].lineno);
        next_tok(p);
        s->expr = parse_expr(p);
        expect_word(p, "to");
        if (peek(p)->kind != T_IDENT) die("add needs a list name after 'to'");
        strcpy(s->name, next_tok(p)->text);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "remove")) {
        s = new_stmt(S_REMOVE, lines[i].lineno);
        next_tok(p);
        if (peek_is(p, T_IDENT, "field")) {
            s->kind = S_REMOVE_FIELD;
            next_tok(p);
            s->expr = parse_additive(p);
        }
        else if (peek_is(p, T_IDENT, "first")) { next_tok(p); s->flag = -1; }
        else if (peek_is(p, T_IDENT, "last")) { next_tok(p); s->flag = -2; }
        else if (peek_is(p, T_IDENT, "item")) {
            next_tok(p);
            s->expr = parse_additive(p);
            s->flag = 0;
        } else die("remove needs first, last, item N, or field \"name\"");
        expect_word(p, "from");
        if (peek(p)->kind != T_IDENT) die("remove needs a name after 'from'");
        strcpy(s->name, next_tok(p)->text);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "set")) {
        next_tok(p);
        if (peek_is(p, T_IDENT, "field")) {
            s = new_stmt(S_SET_FIELD, lines[i].lineno);
            next_tok(p);
            s->expr = parse_additive(p);
            expect_word(p, "of");
            if (peek(p)->kind != T_IDENT) die("set field needs a record name");
            strcpy(s->name, next_tok(p)->text);
            expect_word(p, "to");
            s->expr2 = parse_expr(p);
        } else {
            s = new_stmt(S_SET, lines[i].lineno);
            expect_word(p, "item");
            s->expr = parse_additive(p);
            expect_word(p, "of");
            if (peek(p)->kind != T_IDENT) die("set item needs a list name");
            strcpy(s->name, next_tok(p)->text);
            expect_word(p, "to");
            s->expr2 = parse_expr(p);
        }
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "write") || !strcmp(kw, "append")) {
        s = new_stmt(S_WRITE, lines[i].lineno);
        s->flag = !strcmp(kw, "append");
        next_tok(p);
        s->expr = parse_expr(p);
        expect_word(p, "to");
        expect_word(p, "file");
        s->expr2 = parse_expr(p);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "global")) {
        s = new_stmt(S_GLOBAL, lines[i].lineno);
        next_tok(p);
        copy_name(s->name, p, "global needs a name");
        parse_optional_as_type(p, s->type_ann);
        expect_word(p, "be");
        s->expr = parse_expr(p);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "wait")) {
        s = new_stmt(S_WAIT, lines[i].lineno);
        next_tok(p);
        s->expr = parse_expr(p);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "exit")) {
        s = new_stmt(S_EXIT, lines[i].lineno);
        next_tok(p);
        if (peek_is(p, T_IDENT, "with")) {
            next_tok(p);
            s->expr = parse_expr(p);
        }
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "give")) {
        s = new_stmt(S_GIVE, lines[i].lineno);
        next_tok(p);
        s->expr = parse_expr(p);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "to")) {
        s = new_stmt(S_FUNC, lines[i].lineno);
        next_tok(p);
        copy_name(s->name, p, "to needs a function name");
        if (peek(p)->kind != T_COLON && !peek_is(p, T_IDENT, "giving")) {
            for (;;) {
                if (peek_is(p, T_IDENT, "many")) {
                    next_tok(p);
                    s->variadic = 1;
                    if (peek(p)->kind != T_IDENT)
                        die("many needs a name, like: to total many numbers:");
                }
                if (peek(p)->kind != T_IDENT) die("expected a parameter name");
                if (s->arity >= MAX_PARAMS) die("too many parameters");
                strcpy(s->params[s->arity], next_tok(p)->text);
                if (is_reserved(s->params[s->arity]))
                    die("reserved word cannot be a parameter");
                parse_optional_as_type(p, s->param_types[s->arity]);
                s->arity++;
                if (s->variadic) {
                    if (peek(p)->kind != T_COLON &&
                        !peek_is(p, T_IDENT, "giving"))
                        die("many ... must be the last parameter");
                    break;
                }
                if (peek_is(p, T_IDENT, "and")) { next_tok(p); continue; }
                break;
            }
        }
        if (peek_is(p, T_IDENT, "giving")) {
            next_tok(p);
            parse_type(p, s->ret_type);
        }
        expect(p, T_COLON, "':' at end of function header");
        expect_end(p);
        free_parser(p);
        *pos = i + 1;
        int saved_loop_depth = parse_loop_depth;
        parse_loop_depth = 0;
        parse_block(pos, end, indent, &s->body, &s->nbody);
        parse_loop_depth = saved_loop_depth;
        s->capbody = s->nbody;
        if (s->nbody == 0) {
            cur_line = s->lineno;
            die("function has no body");
        }
        s->file_idx = lines[i].file_idx;
        return s;
    } else if (!strcmp(kw, "when")) {
        s = new_stmt(S_WHEN, lines[i].lineno);
        next_tok(p);
        s->expr = parse_expr(p);
        expect(p, T_COLON, "':' at end of when line");
        expect_end(p);
        free_parser(p);
        *pos = i + 1;
        parse_block(pos, end, indent, &s->body, &s->nbody);
        s->capbody = s->nbody;
        int j = skip_blank(*pos, end);
        if (j < end && lines[j].indent == indent) {
            Parser *q = line_parser(j);
            if (peek_is(q, T_IDENT, "otherwise")) {
                next_tok(q);
                if (peek_is(q, T_IDENT, "when")) {
                    /* otherwise when cond:  (else-if chain) */
                    Stmt *nested = new_stmt(S_WHEN, lines[j].lineno);
                    nested->file_idx = lines[j].file_idx;
                    next_tok(q);
                    nested->expr = parse_expr(q);
                    expect(q, T_COLON, "':' at end of otherwise when line");
                    expect_end(q);
                    free_parser(q);
                    *pos = j + 1;
                    parse_block(pos, end, indent, &nested->body, &nested->nbody);
                    nested->capbody = nested->nbody;
                    /* chain further otherwise / otherwise when */
                    int k = skip_blank(*pos, end);
                    if (k < end && lines[k].indent == indent) {
                        Parser *r = line_parser(k);
                        if (peek_is(r, T_IDENT, "otherwise") &&
                            !peek_at_is(r, 1, "when")) {
                            next_tok(r);
                            expect(r, T_COLON, "':' after otherwise");
                            expect_end(r);
                            free_parser(r);
                            *pos = k + 1;
                            parse_block(pos, end, indent,
                                        &nested->else_body, &nested->nelse);
                            nested->capelse = nested->nelse;
                        } else if (peek_is(r, T_IDENT, "otherwise")) {
                            /* deeper chain: reparse as a when at k by
                             * wrapping: parse_statement cannot start
                             * with otherwise, so handle one more level
                             * through a synthetic nested call below. */
                            free_parser(r);
                            /* Fall through: remaining otherwise-when
                             * lines are handled by wrapping them in
                             * another nested when via recursion on a
                             * shifted view is complex; instead parse
                             * iteratively here. */
                            Stmt *tail = nested;
                            while (k < end && lines[k].indent == indent) {
                                Parser *r2 = line_parser(k);
                                if (!peek_is(r2, T_IDENT, "otherwise")) { free_parser(r2); break; }
                                next_tok(r2);
                                if (peek_is(r2, T_IDENT, "when")) {
                                    Stmt *more = new_stmt(S_WHEN, lines[k].lineno);
                                    more->file_idx = lines[k].file_idx;
                                    next_tok(r2);
                                    more->expr = parse_expr(r2);
                                    expect(r2, T_COLON, "':' at end of otherwise when line");
                                    expect_end(r2);
                                    free_parser(r2);
                                    *pos = k + 1;
                                    parse_block(pos, end, indent, &more->body, &more->nbody);
                                    more->capbody = more->nbody;
                                    tail->else_body = malloc(sizeof(Stmt *));
                                    tail->else_body[0] = more;
                                    tail->nelse = 1; tail->capelse = 1;
                                    tail = more;
                                    k = skip_blank(*pos, end);
                                } else {
                                    expect(r2, T_COLON, "':' after otherwise");
                                    expect_end(r2);
                                    free_parser(r2);
                                    *pos = k + 1;
                                    parse_block(pos, end, indent, &tail->else_body, &tail->nelse);
                                    tail->capelse = tail->nelse;
                                    break;
                                }
                            }
                        } else free_parser(r);
                    }
                    s->else_body = malloc(sizeof(Stmt *));
                    if (!s->else_body) die("out of memory");
                    s->else_body[0] = nested;
                    s->nelse = 1; s->capelse = 1;
                    s->file_idx = lines[i].file_idx;
                    return s;
                }
                expect(q, T_COLON, "':' after otherwise");
                expect_end(q);
                free_parser(q);
                *pos = j + 1;
                parse_block(pos, end, indent, &s->else_body, &s->nelse);
                s->capelse = s->nelse;
                s->file_idx = lines[i].file_idx;
                return s;
            }
            free_parser(q);
        }
        s->file_idx = lines[i].file_idx;
        return s;
    } else if (!strcmp(kw, "repeat")) {
        s = new_stmt(S_REPEAT, lines[i].lineno);
        next_tok(p);
        s->expr = parse_expr(p);
        if (!peek_is(p, T_IDENT, "times")) die("expected 'times'");
        next_tok(p);
        expect(p, T_COLON, "':' at end of repeat line");
        expect_end(p);
        free_parser(p);
        *pos = i + 1;
        parse_loop_depth++;
        parse_block(pos, end, indent, &s->body, &s->nbody);
        parse_loop_depth--;
        s->capbody = s->nbody;
        s->file_idx = lines[i].file_idx;
        return s;
    } else if (!strcmp(kw, "while")) {
        s = new_stmt(S_WHILE, lines[i].lineno);
        next_tok(p);
        s->expr = parse_expr(p);
        expect(p, T_COLON, "':' at end of while line");
        expect_end(p);
        free_parser(p);
        *pos = i + 1;
        parse_loop_depth++;
        parse_block(pos, end, indent, &s->body, &s->nbody);
        parse_loop_depth--;
        s->capbody = s->nbody;
        s->file_idx = lines[i].file_idx;
        return s;
    } else if (!strcmp(kw, "for")) {
        s = new_stmt(S_FOR, lines[i].lineno);
        next_tok(p);
        expect_word(p, "each");
        copy_name(s->name, p, "for each needs a name");
        expect_word(p, "in");
        s->expr = parse_expr(p);
        expect(p, T_COLON, "':' at end of for each line");
        expect_end(p);
        free_parser(p);
        *pos = i + 1;
        parse_loop_depth++;
        parse_block(pos, end, indent, &s->body, &s->nbody);
        parse_loop_depth--;
        s->capbody = s->nbody;
        s->file_idx = lines[i].file_idx;
        return s;
    } else if (!strcmp(kw, "break") || !strcmp(kw, "continue")) {
        if (parse_loop_depth == 0)
            die("break/continue outside a loop");
        s = new_stmt(!strcmp(kw, "break") ? S_BREAK : S_CONTINUE,
                     lines[i].lineno);
        next_tok(p);
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "try")) {
        s = new_stmt(S_TRY, lines[i].lineno);
        next_tok(p);
        expect(p, T_COLON, "':' at end of try line");
        expect_end(p);
        free_parser(p);
        *pos = i + 1;
        parse_block(pos, end, indent, &s->body, &s->nbody);
        s->capbody = s->nbody;
        int j = skip_blank(*pos, end);
        if (j >= end || lines[j].indent != indent)
            die("try needs an otherwise block after it");
        Parser *q = line_parser(j);
        if (!peek_is(q, T_IDENT, "otherwise"))
            die("try needs an otherwise block after it");
        next_tok(q);
        if (peek(q)->kind == T_IDENT) copy_name(s->name, q, "otherwise needs a name");
        expect(q, T_COLON, "':' after otherwise");
        expect_end(q);
        free_parser(q);
        *pos = j + 1;
        parse_block(pos, end, indent, &s->else_body, &s->nelse);
        s->capelse = s->nelse;
        s->file_idx = lines[i].file_idx;
        return s;
    } else if (!strcmp(kw, "serve")) {
        s = new_stmt(S_SERVE, lines[i].lineno);
        next_tok(p);
        expect_word(p, "website");
        expect_word(p, "on");
        expect_word(p, "port");
        s->expr = parse_additive(p);
        if (peek_is(p, T_IDENT, "at")) {
            next_tok(p);
            s->expr2 = parse_additive(p);
        }
        expect_word(p, "with");
        copy_name(s->name, p, "serve website needs a handler function name after 'with'");
        expect_end(p);
        *pos = i + 1;
    } else if (!strcmp(kw, "otherwise")) {
        die("otherwise without a when above it");
    } else if (find_func(kw)) {
        /* A bare call for its effect: greet "lopan" */
        s = new_stmt(S_EXPR, lines[i].lineno);
        s->expr = parse_expr(p);
        expect_end(p);
        *pos = i + 1;
    } else {
        dief("cannot understand", kw);
    }
    free_parser(p);
    if (s) s->file_idx = lines[i].file_idx;
    return s;
}

static void parse_block(int *pos, int end, int parent_indent,
                        Stmt ***out, int *nout) {
    *out = NULL;
    *nout = 0;
    int cap = 0;
    for (;;) {
        *pos = skip_blank(*pos, end);
        if (*pos >= end) break;
        if (lines[*pos].indent <= parent_indent) break;
        Stmt *s = parse_statement(pos, end);
        stmt_add(out, nout, &cap, s);
    }
}

/* ---- shared statement operations ----
 * The tree executor and the bytecode VM both call these, so mutation
 * semantics (add/remove/set/write/ask/for/repeat) cannot drift between
 * them. Each helper consumes the Values passed to it. The target of a
 * mutation is the variable's stored Value; callers check the variable
 * exists first, after evaluating the argument expressions. */
static Value read_ask_value(void) {
    size_t cap = 256, len = 0;
    char *buf = malloc(cap);
    if (!buf) die("out of memory");
    int c;
    int saw = 0;
    while ((c = fgetc(stdin)) != EOF) {
        saw = 1;
        if (c == '\n') break;
        if (len + 2 > cap) {
            cap *= 2;
            char *grown = realloc(buf, cap);
            if (!grown) die("out of memory");
            buf = grown;
        }
        buf[len++] = (char)c;
    }
    if (!saw) { free(buf); die("ask reached end of input"); }
    if (len > 0 && buf[len - 1] == '\r') len--;
    buf[len] = 0;
    char *end;
    errno = 0;
    double num = strtod(buf, &end);
    if (end != buf && *end == 0 &&
        (errno == ERANGE || !isfinite(num) ||
         (num == floor(num) && fabs(num) > MAX_SAFE_INTEGER)))
        die("number too large to represent exactly");
    if (end != buf && *end == 0) { free(buf); return make_num(num); }
    Value result = make_str(buf);
    free(buf);
    return result;
}
static void op_add(Value *target, const char *name, Value v) {
    ensure_unique(target);
    if ((v_kind(*target) == VK_TIME)) {
        if ((v_kind(v) == VK_STR) || (v_kind(v) == VK_LIST) || (v_kind(v) == VK_RECORD) || (v_kind(v) == VK_NULL) || (v_kind(v) == VK_TIME))
            die("adding to a date/time needs a duration like 7 days");
        Value old = *target;
        *target = make_time(v_num(*target) + v_num(v));
        free_value(old);
        free_value(v);
        return;
    }
    if (!(v_kind(*target) == VK_LIST)) dief("add target is not a list or date/time:", name);
    list_push(v_list(*target), v);
    free_value(v);
}
static void op_remove(Value *target, const char *name, int flag, Value idx) {
    ensure_unique(target);
    if (!(v_kind(*target) == VK_LIST)) dief("remove target is not a list:", name);
    List *l = v_list(*target);
    if (l->n == 0) die("remove from an empty list");
    int at = flag == -1 ? 0 : flag == -2 ? l->n - 1
             : need_index(&idx, l->n, "item");
    free_value(idx);
    free_value(l->items[at]);
    memmove(&l->items[at], &l->items[at + 1],
            sizeof(Value) * (l->n - at - 1));
    l->n--;
}
static void op_set_item(Value *target, const char *name, Value idx, Value v) {
    ensure_unique(target);
    if (!(v_kind(*target) == VK_LIST)) dief("set item target is not a list:", name);
    int at = need_index(&idx, v_list(*target)->n, "item");
    free_value(v_list(*target)->items[at]);
    v_list(*target)->items[at] = clone_value(v);
    free_value(idx);
    free_value(v);
}
static void op_set_field(Value *target, const char *name, Value keyv, Value v) {
    ensure_unique(target);
    const char *key = need_text(&keyv, "field name needs text");
    if (!(v_kind(*target) == VK_RECORD)) dief("set field target is not a record:", name);
    record_set(v_rec(*target), key, v);
    free_value(keyv);
    free_value(v);
}
static void op_remove_field(Value *target, const char *name, Value keyv) {
    ensure_unique(target);
    const char *key = need_text(&keyv, "field name needs text");
    if (!(v_kind(*target) == VK_RECORD)) dief("remove field target is not a record:", name);
    Record *r = v_rec(*target);
    int at = record_find(r, key);
    if (at < 0) {
        char buf[512];
        snprintf(buf, sizeof(buf), "record has no field '%s'", key);
        die(buf);
    }
    free(r->keys[at]);
    free_value(r->items[at]);
    memmove(&r->keys[at], &r->keys[at + 1],
            sizeof(char *) * (r->n - at - 1));
    memmove(&r->items[at], &r->items[at + 1],
            sizeof(Value) * (r->n - at - 1));
    r->n--;
    record_rehash(r);
    free_value(keyv);
}
static void op_write(Value v, Value pathv, int append) {
    const char *path = need_text(&pathv, "file path needs text");
    char *path_copy = strdup(path);
    if (!path_copy) die("out of memory");
    char *text = value_to_text(&v);
    free_value(v);
    free_value(pathv);
    FILE *f = fopen(path_copy, append ? "a" : "w");
    if (!f) dief("cannot open file for writing:", path_copy);
    int failed = fputs(text, f) == EOF || fclose(f) != 0;
    free(text);
    if (failed) dief("could not write to file:", path_copy);
    free(path_copy);
}
static long long op_repeat_count(Value count) {
    if ((v_kind(count) == VK_STR) || (v_kind(count) == VK_LIST) || (v_kind(count) == VK_RECORD) ||
        (v_kind(count) == VK_NULL) || v_num(count) < 0 ||
        v_num(count) != floor(v_num(count)) || v_num(count) > MAX_SAFE_INTEGER)
        die("repeat needs a whole number of times, zero or more");
    long long n = (long long)v_num(count);
    free_value(count);
    return n;
}
/* for each: a record walks its field names; the iterated list is a
 * snapshot, so changing the source list inside the loop has no effect
 * on the iteration. Consumes list, returns the snapshot. */
static Value op_for_snapshot(Value list) {
    if ((v_kind(list) == VK_RECORD)) {
        Value keys = make_list();
        for (int k = 0; k < v_rec(list)->n; k++) {
            Value key = make_str(v_rec(list)->keys[k]);
            list_push(v_list(keys), key);
            free_value(key);
        }
        free_value(list);
        list = keys;
    }
    if (!(v_kind(list) == VK_LIST)) die("for each needs a list or a record");
    Value snapshot = clone_value(list);
    free_value(list);
    return snapshot;
}

/* ---- tree execution: walk the statement AST (--tree mode) ---- */
static int exit_code_from_value(Value v) {
    if ((v_kind(v) == VK_STR) || (v_kind(v) == VK_LIST) ||
        (v_kind(v) == VK_RECORD) || (v_kind(v) == VK_NULL) ||
        (v_kind(v) == VK_TIME) || v_num(v) != floor(v_num(v)) ||
        v_num(v) < 0 || v_num(v) > 255)
        die("exit code must be a whole number from 0 to 255");
    return (int)v_num(v);
}
static Value tree_website_handler(const char *name, Value request) {
    Func *f = find_func(name);
    if (!f || !f->defined) dief("unknown name", name);
    Value result = call_function(f, &request, 1);
    free_value(request);
    return result;
}
static void check_website_handler(Func *f, const char *name) {
    if (!f || !f->defined) dief("unknown name", name);
    if (f->variadic ? f->arity - 1 > 1 : f->arity != 1) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "website handler '%s' needs 1 argument, like: to %s request:",
                 name, name);
        die(buf);
    }
}
static void exec_stmt(Stmt *s) {
    cur_line = s->lineno;
    cur_col = s->col > 0 ? s->col : 1;
    cur_file = source_files[s->file_idx];
    switch (s->kind) {
    case S_LET: {
        Value v = eval_expr(s->expr);
        set_var(s->name, v);
        free_value(v);
        break;
    }
    case S_ASK: {
        Value v = read_ask_value();
        set_var(s->name, v);
        free_value(v);
        break;
    }
    case S_SHOW:
        for (int k = 0; k < s->nexprs; k++) {
            Value v = eval_expr(s->exprs[k]);
            printf("%s", k ? " " : "");
            print_value(&v);
            free_value(v);
        }
        printf("\n");
        fflush(stdout);
        break;
    case S_ADD: {
        Value v = eval_expr(s->expr);
        Var *x = find_var_for_mutation(s->name);
        if (!x) dief("unknown name", s->name);
        op_add(&x->value, s->name, v);
        break;
    }
    case S_REMOVE: {
        Value idx = s->expr ? eval_expr(s->expr) : make_num(0);
        Var *x = find_var_for_mutation(s->name);
        if (!x) dief("unknown name", s->name);
        op_remove(&x->value, s->name, s->flag, idx);
        break;
    }
    case S_SET: {
        Value idx = eval_expr(s->expr);
        Value v = eval_expr(s->expr2);
        Var *x = find_var_for_mutation(s->name);
        if (!x) dief("unknown name", s->name);
        op_set_item(&x->value, s->name, idx, v);
        break;
    }
    case S_SET_FIELD: {
        Value keyv = eval_expr(s->expr);
        Value v = eval_expr(s->expr2);
        Var *x = find_var_for_mutation(s->name);
        if (!x) dief("unknown name", s->name);
        op_set_field(&x->value, s->name, keyv, v);
        break;
    }
    case S_REMOVE_FIELD: {
        Value keyv = eval_expr(s->expr);
        Var *x = find_var_for_mutation(s->name);
        if (!x) dief("unknown name", s->name);
        op_remove_field(&x->value, s->name, keyv);
        break;
    }
    case S_WRITE: {
        Value v = eval_expr(s->expr);
        Value pathv = eval_expr(s->expr2);
        op_write(v, pathv, s->flag);
        break;
    }
    case S_GLOBAL: {
        Value v = eval_expr(s->expr);
        mark_global_name(s->name);
        set_var(s->name, v);
        free_value(v);
        break;
    }
    case S_WAIT: {
        Value v = eval_expr(s->expr);
        if (v_kind(v) != VK_NUM) die("wait needs a number of seconds");
        if (v_num(v) < 0) die("wait needs a number of seconds that is 0 or more");
        double seconds = v_num(v);
        free_value(v);
        struct timespec ts;
        ts.tv_sec = (time_t)seconds;
        ts.tv_nsec = (long)((seconds - (double)ts.tv_sec) * 1e9);
        while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
        break;
    }
    case S_EXIT: {
        int code = 0;
        if (s->expr) {
            Value v = eval_expr(s->expr);
            code = exit_code_from_value(v);
            free_value(v);
        }
        upi_fail(code);
    }
    case S_GIVE:
        if (call_depth == 0) die("give outside a function");
        return_value = eval_expr(s->expr);
        returning = 1;
        break;
    case S_FUNC: {
        Func *f = find_func(s->name);
        if (!f) {
            f = new_func_slot();
            strcpy(f->name, s->name);
        }
        f->arity = s->arity;
        f->variadic = s->variadic;
        strcpy(f->ret_type, s->ret_type);
        for (int k = 0; k < s->arity; k++) {
            strcpy(f->params[k], s->params[k]);
            strcpy(f->param_types[k], s->param_types[k]);
        }
        f->body = s->body;
        f->nbody = s->nbody;
        f->defined = 1;
        break;
    }
    case S_WHEN: {
        Value cond = eval_expr(s->expr);
        int take_body = truthy(&cond);
        free_value(cond);
        if (take_body) exec_stmts(s->body, s->nbody);
        else if (s->nelse > 0) exec_stmts(s->else_body, s->nelse);
        break;
    }
    case S_REPEAT: {
        long long repeat_count = op_repeat_count(eval_expr(s->expr));
        for (long long t = 0; t < repeat_count && !returning; t++) {
            loop_continue = 0;
            exec_stmts(s->body, s->nbody);
            if (loop_break) { loop_break = 0; break; }
        }
        loop_continue = 0;
        break;
    }
    case S_WHILE:
        /* No hidden iteration cap: the loop runs until its condition
         * is false. A condition that never turns false loops forever,
         * exactly as written. */
        while (!returning) {
            cur_line = s->lineno;
            cur_file = source_files[s->file_idx];
            Value cond = eval_expr(s->expr);
            int keep_going = truthy(&cond);
            free_value(cond);
            if (!keep_going) break;
            loop_continue = 0;
            exec_stmts(s->body, s->nbody);
            if (loop_break) { loop_break = 0; break; }
        }
        loop_continue = 0;
        break;
    case S_EXPR: {
        Value v = eval_expr(s->expr);
        free_value(v);
        break;
    }
    case S_SERVE: {
        check_website_handler(find_func(s->name), s->name);
        Value port = eval_expr(s->expr);
        Value host = s->expr2 ? eval_expr(s->expr2) : make_null();
        serve_website(port, host, s->name, tree_website_handler);
        break;
    }
    case S_FOR: {
        Value snapshot = op_for_snapshot(eval_expr(s->expr));
        for (int k = 0; k < v_list(snapshot)->n && !returning; k++) {
            if (cur_scope != 0) set_local_var(s->name, v_list(snapshot)->items[k]);
            else set_var(s->name, v_list(snapshot)->items[k]);
            loop_continue = 0;
            exec_stmts(s->body, s->nbody);
            if (loop_break) { loop_break = 0; break; }
        }
        loop_continue = 0;
        free_value(snapshot);
        break;
    }
    case S_BREAK:
        loop_break = 1;
        break;
    case S_CONTINUE:
        loop_continue = 1;
        break;
    case S_TRY: {
        TryHandler *handler = calloc(1, sizeof(TryHandler));
        if (!handler) die("out of memory");
        handler->call_depth = call_depth;
        handler->call_stack_depth = call_stack_depth;
        handler->scope = cur_scope;
        handler->next = try_top;
        try_top = handler;
        if (setjmp(handler->buf) == 0) {
            exec_stmts(s->body, s->nbody);
            try_top = handler->next;
            free(handler);
        } else {
            try_top = handler->next;
            /* Unwind: drop locals of calls made inside the try. */
            for (int scope = next_scope - 1; scope > handler->scope; scope--)
                drop_scope_vars(scope);
            cur_scope = handler->scope;
            call_depth = handler->call_depth;
            call_stack_depth = handler->call_stack_depth;
            returning = 0;
            loop_break = 0; loop_continue = 0;
            if (s->name[0]) {
                Value message = make_str(handler->message);
                if (cur_scope != 0) set_local_var(s->name, message);
                else set_var(s->name, message);
                free_value(message);
            }
            free(handler);
            exec_stmts(s->else_body, s->nelse);
        }
        break;
    }
    }
}
static void exec_stmts(Stmt **stmts, int nstmts) {
    for (int i = 0; i < nstmts && !returning && !loop_break &&
         !loop_continue; i++)
        exec_stmt(stmts[i]);
}

/* ---- bytecode compiler + stack VM (default execution) ----
 * The AST is compiled once into bytecode chunks (one for the program,
 * one per function definition) and a stack VM executes them. Semantics
 * match the tree executor exactly, including error messages, line
 * numbers, evaluation order, and non-leaking function locals:
 *
 * Variables live in numbered slots resolved at compile time, each with
 * a defined flag, so reading a name that was never assigned is still
 * an "unknown name" error and the variable limit still applies.
 *
 * A call saves only the slots the callee may write (its parameters and
 * every name its body assigns or mutates, collected at compile time)
 * and restores them on return. That is observably identical to the
 * tree executor's whole-environment snapshot: reads see the caller's
 * values, writes never leak, and nested calls restore in LIFO order.
 * It just avoids copying every variable on every call.
 *
 * Every stack Value is owned by the stack; loads clone, stores and
 * returns move. Builtins and mutation statements are the same shared
 * helpers the tree executor calls. */
typedef enum {
    OP_CONST, OP_NULL, OP_LOAD, OP_STORE, OP_ASK,
    OP_SHOW, OP_SHOW_END,
    OP_ADD_TO, OP_REMOVE, OP_SET_ITEM, OP_SET_FIELD, OP_REMOVE_FIELD,
    OP_WRITE, OP_DEF_FUNC, OP_CHECK_FUNC, OP_CALL, OP_RETURN, OP_HALT, OP_POP,
    OP_DIE_GIVE, OP_EXIT, OP_WAIT, OP_STORE_GLOBAL, OP_JUMP, OP_JUMP_IF_FALSE, OP_SERVE,
    OP_REPEAT_SETUP, OP_REPEAT_NEXT, OP_FOR_SETUP, OP_FOR_NEXT,
    OP_BUILD_LIST, OP_BUILD_RECORD, OP_BUILTIN,
    OP_NEG, OP_NOT, OP_PLUS,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_EQ, OP_NE, OP_GT, OP_LT, OP_GE, OP_LE,
    OP_CONTAINS, OP_STARTS, OP_ENDS, OP_MATCHES, OP_AND, OP_OR,
    OP_TRUTHY, OP_JUMP_IF_TRUE, OP_TRY_PUSH, OP_TRY_POP, OP_FOR_END, OP_APPEND_SLOT
} OpCode;

typedef struct {
    int op;
    int arg;
    int arg2;
    int line;
    int col;
    int file_idx;
} Instr;

struct Chunk {
    Instr *code;
    int ncode, capcode;
    Value *consts;
    int nconsts, capconsts;
    int *write_slots;   /* local slots a call must save/restore */
    int *write_module;  /* module slot to initialise each local from, or -1 */
    int nwrite, capwrite;
    int param_slots[MAX_PARAMS];
    int niter;          /* for-each statements in this chunk */
    int nrepeat;        /* repeat statements in this chunk */
};

#define MAX_CHUNK_CODE 1048576
#define MAX_CHUNK_CONSTS 262144

/* Variable slots, resolved by name at compile time via a hash table. */
typedef struct {
    char *name;
    Value value;
    int defined;
    int is_global;
    int scope_id;   /* 0 = module, >0 = one function's locals */
} Slot;
static Slot *slots = NULL;
static int nslots = 0, capslots = 0, ndefined = 0;
static int *slot_hash = NULL; /* slot index + 1, 0 = empty */
static int slot_hash_cap = 0;

static unsigned name_hash(const char *s) {
    unsigned h = 5381;
    while (*s) h = h * 33 + (unsigned char)*s++;
    return h;
}
static void slot_hash_grow(void) {
    int cap = slot_hash_cap ? slot_hash_cap * 2 : 1024;
    int *table = calloc(cap, sizeof(int));
    if (!table) die("out of memory");
    for (int i = 0; i < nslots; i++) {
        unsigned at = (name_hash(slots[i].name) +
                       (unsigned)slots[i].scope_id * 2654435761u) &
                      (unsigned)(cap - 1);
        while (table[at]) at = (at + 1) & (unsigned)(cap - 1);
        table[at] = i + 1;
    }
    free(slot_hash);
    slot_hash = table;
    slot_hash_cap = cap;
}
static int slot_for_scoped(const char *name, int scope_id) {
    if (!slot_hash_cap || (nslots + 1) * 10 > slot_hash_cap * 7)
        slot_hash_grow();
    unsigned at = (name_hash(name) +
                   (unsigned)scope_id * 2654435761u) &
                  (unsigned)(slot_hash_cap - 1);
    while (slot_hash[at]) {
        int idx = slot_hash[at] - 1;
        if (slots[idx].scope_id == scope_id &&
            !strcmp(slots[idx].name, name)) return idx;
        at = (at + 1) & (unsigned)(slot_hash_cap - 1);
    }
    if (nslots == capslots) {
        int cap = capslots ? capslots * 2 : 64;
        Slot *grown = realloc(slots, sizeof(Slot) * cap);
        if (!grown) die("out of memory");
        slots = grown;
        capslots = cap;
    }
    int idx = nslots++;
    slots[idx].name = strdup(name);
    if (!slots[idx].name) die("out of memory");
    slots[idx].value = make_num(0);
    slots[idx].defined = 0;
    slots[idx].is_global = 0;
    slots[idx].scope_id = scope_id;
    slot_hash[at] = idx + 1;
    return idx;
}
static int slot_for(const char *name) { return slot_for_scoped(name, 0); }
static void store_slot(int idx, Value v) { /* takes ownership of v */
    Slot *sl = &slots[idx];
    if (!sl->defined) {
        sl->defined = 1;
        ndefined++;
    }
    free_value(sl->value);
    sl->value = v;
}
static Slot *need_slot(int idx) {
    Slot *sl = &slots[idx];
    if (!sl->defined) dief("unknown name", sl->name);
    return sl;
}

/* Function definitions compiled from S_FUNC statements. Executing a
 * definition (OP_DEF_FUNC) registers it, exactly like the tree
 * executor: a function is only callable after its definition runs. */
typedef struct {
    char name[MAX_NAME + 1];
    char params[MAX_PARAMS][MAX_NAME + 1];
    int arity;
    int variadic;
    Chunk *chunk;
} FuncDef;
static FuncDef *func_defs = NULL;
static int nfunc_defs = 0, capfunc_defs = 0;
static Chunk **all_chunks = NULL;
static int nall_chunks = 0, capall_chunks = 0;

static Chunk *new_chunk(void) {
    Chunk *c = calloc(1, sizeof(Chunk));
    if (!c) die("out of memory");
    if (nall_chunks == capall_chunks) {
        int cap = capall_chunks ? capall_chunks * 2 : 16;
        Chunk **grown = realloc(all_chunks, sizeof(Chunk *) * cap);
        if (!grown) die("out of memory");
        all_chunks = grown;
        capall_chunks = cap;
    }
    all_chunks[nall_chunks++] = c;
    return c;
}
static int func_index_for(const char *name) {
    Func *f = find_func(name);
    if (f) return func_index_of(f);
    f = new_func_slot();
    strcpy(f->name, name);
    f->arity = 0;
    f->defined = 0;
    f->body = NULL;
    f->nbody = 0;
    f->chunk = NULL;
    return nfuncs - 1;
}

typedef struct {
    Chunk *chunk;
    int in_function;
    int line;
    int col;
    int file_idx;
    int scope_id;
    int try_depth;
    char assigned[512][MAX_NAME + 1];
    int nassigned;
} Compiler;
static int compile_scope_counter = 0;
static int compiler_is_assigned(Compiler *c, const char *name) {
    for (int i = 0; i < c->nassigned; i++)
        if (!strcmp(c->assigned[i], name)) return 1;
    return 0;
}
static void compiler_assign(Compiler *c, const char *name) {
    if (compiler_is_assigned(c, name)) return;
    if (c->nassigned >= 512) die("too many local variables in one function");
    snprintf(c->assigned[c->nassigned++], MAX_NAME + 1, "%s", name);
}
static void collect_assigned(Compiler *c, Stmt **stmts, int n) {
    for (int i = 0; i < n; i++) {
        Stmt *st = stmts[i];
        if (st->kind == S_FUNC) continue; /* nested function: own locals */
        if ((st->kind == S_LET || st->kind == S_ASK || st->kind == S_FOR ||
             st->kind == S_ADD || st->kind == S_REMOVE || st->kind == S_SET ||
             st->kind == S_SET_FIELD || st->kind == S_REMOVE_FIELD ||
             (st->kind == S_TRY && st->name[0])) &&
            !is_global_name(st->name))
            compiler_assign(c, st->name);
        collect_assigned(c, st->body, st->nbody);
        collect_assigned(c, st->else_body, st->nelse);
    }
}
static void collect_globals(Stmt **stmts, int n) {
    for (int i = 0; i < n; i++) {
        if (stmts[i]->kind == S_GLOBAL) mark_global_name(stmts[i]->name);
        collect_globals(stmts[i]->body, stmts[i]->nbody);
        collect_globals(stmts[i]->else_body, stmts[i]->nelse);
    }
}
/* Compile-time loop context for break/continue patching. */
#define MAX_COMPILE_LOOPS 64
static struct {
    int break_jumps[256]; int nbreak;
    int continue_jumps[256]; int ncontinue;
    int continue_target; /* -1 = patch later */
    int try_depth;
    int for_id;          /* >=0 for for-each (needs OP_FOR_END on break) */
} compile_loops[MAX_COMPILE_LOOPS];
static int compile_loop_depth = 0;

static int emit(Compiler *c, int op, int arg, int arg2) {
    Chunk *ch = c->chunk;
    if (ch->ncode == ch->capcode) {
        int cap = ch->capcode ? ch->capcode * 2 : 64;
        Instr *grown = realloc(ch->code, sizeof(Instr) * cap);
        if (!grown) die("out of memory");
        ch->code = grown;
        ch->capcode = cap;
    }
    ch->code[ch->ncode].op = op;
    ch->code[ch->ncode].arg = arg;
    ch->code[ch->ncode].arg2 = arg2;
    ch->code[ch->ncode].line = c->line;
    ch->code[ch->ncode].col = c->col > 0 ? c->col : 1;
    ch->code[ch->ncode].file_idx = c->file_idx;
    return ch->ncode++;
}
static int add_const(Compiler *c, Value v) { /* takes ownership */
    Chunk *ch = c->chunk;
    if (ch->nconsts == ch->capconsts) {
        int cap = ch->capconsts ? ch->capconsts * 2 : 32;
        Value *grown = realloc(ch->consts, sizeof(Value) * cap);
        if (!grown) die("out of memory");
        ch->consts = grown;
        ch->capconsts = cap;
    }
    ch->consts[ch->nconsts] = v;
    return ch->nconsts++;
}
static void note_write(Compiler *c, int slot, int module_slot) {
    Chunk *ch = c->chunk;
    for (int i = 0; i < ch->nwrite; i++)
        if (ch->write_slots[i] == slot) return;
    if (ch->nwrite == ch->capwrite) {
        int cap = ch->capwrite ? ch->capwrite * 2 : 8;
        int *grown = realloc(ch->write_slots, sizeof(int) * cap);
        if (!grown) die("out of memory");
        ch->write_slots = grown;
        grown = realloc(ch->write_module, sizeof(int) * cap);
        if (!grown) die("out of memory");
        ch->write_module = grown;
        ch->capwrite = cap;
    }
    ch->write_slots[ch->nwrite] = slot;
    ch->write_module[ch->nwrite] = module_slot;
    ch->nwrite++;
}
static int local_slot(Compiler *c, const char *name, int init_from_module) {
    int slot = slot_for_scoped(name, c->scope_id);
    note_write(c, slot, init_from_module ? slot_for(name) : -1);
    return slot;
}
static int write_slot(Compiler *c, const char *name) {
    if (c->in_function && compiler_is_assigned(c, name))
        return local_slot(c, name, 1);
    return slot_for(name);
}
static int read_slot(Compiler *c, const char *name) {
    if (c->in_function && compiler_is_assigned(c, name))
        return local_slot(c, name, 1);
    return slot_for(name);
}

static const char *const builtin_names[] = {
    "parsejson", "json", "field", "length", "first", "last",
    "uppercase", "lowercase", "fields", "item", "trim", "split",
    "join", "replace", "replacematching", "find", "findall", "extract",
    "read", "readlines", "fileexists",
    "now", "today", "date", "datetext", "moment", "momenttimestamp",
    "timetext", "year", "month", "day", "hour", "minute", "second",
    "weekday", "monthname", "timestamp", "between",
    "httpget", "httppost", "httppostjson", "httpgetall",
    "starthttpget", "finish", "arguments",
    "numberof", "textof", "substring", "byte",
    "gpuavailable", "gpuinfo", "gpuadd", "gpumultiply", "gpudot",
    "gpusum", "gpurelu", "gpumatmul", NULL
};
static int builtin_id(const char *name) {
    for (int i = 0; builtin_names[i]; i++)
        if (!strcmp(name, builtin_names[i])) return i;
    dief("unknown builtin", name);
    return 0;
}

static void compile_expr(Compiler *c, Expr *e);
static void compile_stmts(Compiler *c, Stmt **stmts, int nstmts);

static void compile_expr(Compiler *c, Expr *e) {
    if (e->col > 0) c->col = e->col;
    switch (e->kind) {
    case E_NUM:
        emit(c, OP_CONST, add_const(c, make_num(e->num)), 0);
        break;
    case E_STR:
        emit(c, OP_CONST, add_const(c, make_str(e->text)), 0);
        break;
    case E_NULL:
        emit(c, OP_NULL, 0, 0);
        break;
    case E_VAR:
        emit(c, OP_LOAD, read_slot(c, e->text), 0);
        break;
    case E_LIST:
        for (int i = 0; i < e->nchildren; i++)
            compile_expr(c, e->children[i]);
        emit(c, OP_BUILD_LIST, e->nchildren, 0);
        break;
    case E_RECORD:
        for (int i = 0; i + 1 < e->nchildren; i += 2) {
            emit(c, OP_CONST, add_const(c, make_str(e->children[i]->text)), 0);
            compile_expr(c, e->children[i + 1]);
        }
        emit(c, OP_BUILD_RECORD, e->nchildren / 2, 0);
        break;
    case E_CALL: {
        int idx = func_index_for(e->text);
        /* The tree executor checks the function exists before
         * evaluating arguments; keep that order. Arity is checked by
         * OP_CALL after the arguments, also as before. */
        emit(c, OP_CHECK_FUNC, idx, 0);
        for (int i = 0; i < e->nchildren; i++)
            compile_expr(c, e->children[i]);
        emit(c, OP_CALL, idx, e->nchildren);
        break;
    }
    case E_BUILTIN:
        if (!strcmp(e->text, "between")) {
            double factor = time_unit_seconds(e->children[0]->text);
            static const double factors[] = {1, 60, 3600, 86400, 604800};
            int unit = 0;
            for (int i = 0; i < 5; i++)
                if (factors[i] == factor) unit = i + 1;
            compile_expr(c, e->children[1]);
            compile_expr(c, e->children[2]);
            emit(c, OP_BUILTIN, builtin_id(e->text), 2 | (unit << 8));
        } else {
            for (int i = 0; i < e->nchildren; i++)
                compile_expr(c, e->children[i]);
            emit(c, OP_BUILTIN, builtin_id(e->text), e->nchildren);
        }
        break;
    case E_UNARY:
        compile_expr(c, e->left);
        emit(c, !strcmp(e->text, "-") ? OP_NEG
                : !strcmp(e->text, "+") ? OP_PLUS : OP_NOT, 0, 0);
        break;
    case E_BINARY: {
        if (!strcmp(e->text, "and") || !strcmp(e->text, "or")) {
            int is_and = !strcmp(e->text, "and");
            compile_expr(c, e->left);
            emit(c, OP_TRUTHY, 0, 0);
            int jump = emit(c, is_and ? OP_JUMP_IF_FALSE : OP_JUMP_IF_TRUE, 0, 0);
            compile_expr(c, e->right);
            emit(c, OP_TRUTHY, 0, 0);
            int jump_end = emit(c, OP_JUMP, 0, 0);
            c->chunk->code[jump].arg = c->chunk->ncode;
            emit(c, OP_CONST, add_const(c, make_num(is_and ? 0 : 1)), 0);
            c->chunk->code[jump_end].arg = c->chunk->ncode;
            break;
        }
        compile_expr(c, e->left);
        compile_expr(c, e->right);
        int op;
        if (!strcmp(e->text, "+")) op = OP_ADD;
        else if (!strcmp(e->text, "-")) op = OP_SUB;
        else if (!strcmp(e->text, "*")) op = OP_MUL;
        else if (!strcmp(e->text, "/")) op = OP_DIV;
        else if (!strcmp(e->text, "%")) op = OP_MOD;
        else if (!strcmp(e->text, "==")) op = OP_EQ;
        else if (!strcmp(e->text, "!=")) op = OP_NE;
        else if (!strcmp(e->text, ">")) op = OP_GT;
        else if (!strcmp(e->text, "<")) op = OP_LT;
        else if (!strcmp(e->text, ">=")) op = OP_GE;
        else if (!strcmp(e->text, "<=")) op = OP_LE;
        else if (!strcmp(e->text, "contains")) op = OP_CONTAINS;
        else if (!strcmp(e->text, "starts")) op = OP_STARTS;
        else if (!strcmp(e->text, "ends")) op = OP_ENDS;
        else if (!strcmp(e->text, "matches")) op = OP_MATCHES;
        else if (!strcmp(e->text, "and")) op = OP_AND;
        else op = OP_OR;
        emit(c, op, 0, 0);
        break;
    }
    }
}

static void compile_stmt(Compiler *c, Stmt *s) {
    c->line = s->lineno;
    c->col = s->col > 0 ? s->col : 1;
    c->file_idx = s->file_idx;
    switch (s->kind) {
    case S_LET:
        if (s->expr && s->expr->kind == E_BINARY && !strcmp(s->expr->text, "+") &&
            s->expr->left && s->expr->left->kind == E_VAR &&
            !strcmp(s->expr->left->text, s->name)) {
            int slot = write_slot(c, s->name);
            compile_expr(c, s->expr->right);
            emit(c, OP_APPEND_SLOT, slot, 0);
            break;
        }
        compile_expr(c, s->expr);
        emit(c, OP_STORE, write_slot(c, s->name), 0);
        break;
    case S_ASK:
        emit(c, OP_ASK, write_slot(c, s->name), 0);
        break;
    case S_SHOW:
        for (int k = 0; k < s->nexprs; k++) {
            compile_expr(c, s->exprs[k]);
            emit(c, OP_SHOW, k > 0, 0);
        }
        emit(c, OP_SHOW_END, 0, 0);
        break;
    case S_ADD:
        compile_expr(c, s->expr);
        emit(c, OP_ADD_TO, write_slot(c, s->name), 0);
        break;
    case S_REMOVE:
        if (s->expr) compile_expr(c, s->expr);
        emit(c, OP_REMOVE, write_slot(c, s->name), s->flag);
        break;
    case S_SET:
        compile_expr(c, s->expr);
        compile_expr(c, s->expr2);
        emit(c, OP_SET_ITEM, write_slot(c, s->name), 0);
        break;
    case S_SET_FIELD:
        compile_expr(c, s->expr);
        compile_expr(c, s->expr2);
        emit(c, OP_SET_FIELD, write_slot(c, s->name), 0);
        break;
    case S_REMOVE_FIELD:
        compile_expr(c, s->expr);
        emit(c, OP_REMOVE_FIELD, write_slot(c, s->name), 0);
        break;
    case S_WRITE:
        compile_expr(c, s->expr);
        compile_expr(c, s->expr2);
        emit(c, OP_WRITE, s->flag, 0);
        break;
    case S_GLOBAL:
        compile_expr(c, s->expr);
        emit(c, OP_STORE_GLOBAL, slot_for(s->name), 0);
        break;
    case S_WAIT:
        compile_expr(c, s->expr);
        emit(c, OP_WAIT, 0, 0);
        break;
    case S_EXIT:
        if (s->expr) {
            compile_expr(c, s->expr);
            emit(c, OP_EXIT, 1, 0);
        } else {
            emit(c, OP_EXIT, 0, 0);
        }
        break;
    case S_GIVE:
        if (!c->in_function) {
            /* The tree executor rejects give before evaluating it. */
            emit(c, OP_DIE_GIVE, 0, 0);
        } else {
            compile_expr(c, s->expr);
            for (int k = 0; k < c->try_depth; k++)
                emit(c, OP_TRY_POP, 0, 0);
            emit(c, OP_RETURN, 0, 0);
        }
        break;
    case S_FUNC: {
        Chunk *body = new_chunk();
        Compiler inner;
        memset(&inner, 0, sizeof(inner));
        inner.chunk = body;
        inner.in_function = 1;
        inner.line = s->lineno;
        inner.file_idx = s->file_idx;
        inner.scope_id = ++compile_scope_counter;
        for (int k = 0; k < s->arity; k++) compiler_assign(&inner, s->params[k]);
        collect_assigned(&inner, s->body, s->nbody);
        for (int k = 0; k < s->arity; k++)
            body->param_slots[k] = local_slot(&inner, s->params[k], 0);
        int saved_loop_depth = compile_loop_depth;
        compile_loop_depth = 0;
        compile_stmts(&inner, s->body, s->nbody);
        compile_loop_depth = saved_loop_depth;
        inner.line = s->lineno;
        emit(&inner, OP_HALT, 0, 0);
        if (nfunc_defs == capfunc_defs) {
            int cap = capfunc_defs ? capfunc_defs * 2 : 16;
            FuncDef *grown = realloc(func_defs, sizeof(FuncDef) * cap);
            if (!grown) die("out of memory");
            func_defs = grown;
            capfunc_defs = cap;
        }
        int def = nfunc_defs++;
        strcpy(func_defs[def].name, s->name);
        func_defs[def].arity = s->arity;
        func_defs[def].variadic = s->variadic;
        for (int k = 0; k < s->arity; k++)
            strcpy(func_defs[def].params[k], s->params[k]);
        func_defs[def].chunk = body;
        c->line = s->lineno;
        emit(c, OP_DEF_FUNC, def, 0);
        break;
    }
    case S_WHEN: {
        compile_expr(c, s->expr);
        int jump_false = emit(c, OP_JUMP_IF_FALSE, 0, 0);
        compile_stmts(c, s->body, s->nbody);
        if (s->nelse > 0) {
            c->line = s->lineno;
            int jump_end = emit(c, OP_JUMP, 0, 0);
            c->chunk->code[jump_false].arg = c->chunk->ncode;
            compile_stmts(c, s->else_body, s->nelse);
            c->chunk->code[jump_end].arg = c->chunk->ncode;
        } else {
            c->chunk->code[jump_false].arg = c->chunk->ncode;
        }
        break;
    }
    case S_WHILE: {
        int start = c->chunk->ncode;
        compile_expr(c, s->expr);
        c->line = s->lineno;
        int jump_false = emit(c, OP_JUMP_IF_FALSE, 0, 0);
        if (compile_loop_depth >= MAX_COMPILE_LOOPS) die("loops nested too deeply");
        int li = compile_loop_depth++;
        memset(&compile_loops[li], 0, sizeof(compile_loops[li]));
        compile_loops[li].continue_target = start;
        compile_loops[li].try_depth = c->try_depth;
        compile_loops[li].for_id = -1;
        compile_stmts(c, s->body, s->nbody);
        compile_loop_depth--;
        c->line = s->lineno;
        emit(c, OP_JUMP, start, 0);
        int end_ip = c->chunk->ncode;
        c->chunk->code[jump_false].arg = end_ip;
        for (int k = 0; k < compile_loops[li].nbreak; k++)
            c->chunk->code[compile_loops[li].break_jumps[k]].arg = end_ip;
        break;
    }
    case S_REPEAT: {
        int id = c->chunk->nrepeat++;
        compile_expr(c, s->expr);
        c->line = s->lineno;
        int setup = emit(c, OP_REPEAT_SETUP, id, 0);
        int body_start = c->chunk->ncode;
        if (compile_loop_depth >= MAX_COMPILE_LOOPS) die("loops nested too deeply");
        int li = compile_loop_depth++;
        memset(&compile_loops[li], 0, sizeof(compile_loops[li]));
        compile_loops[li].continue_target = -1;
        compile_loops[li].try_depth = c->try_depth;
        compile_loops[li].for_id = -1;
        compile_stmts(c, s->body, s->nbody);
        compile_loop_depth--;
        c->line = s->lineno;
        int next_ip = emit(c, OP_REPEAT_NEXT, id, body_start);
        int end_ip = c->chunk->ncode;
        c->chunk->code[setup].arg2 = end_ip;
        for (int k = 0; k < compile_loops[li].nbreak; k++)
            c->chunk->code[compile_loops[li].break_jumps[k]].arg = end_ip;
        for (int k = 0; k < compile_loops[li].ncontinue; k++)
            c->chunk->code[compile_loops[li].continue_jumps[k]].arg = next_ip;
        break;
    }
    case S_EXPR:
        compile_expr(c, s->expr);
        emit(c, OP_POP, 0, 0);
        break;
    case S_SERVE:
        compile_expr(c, s->expr);
        if (s->expr2) compile_expr(c, s->expr2);
        else emit(c, OP_NULL, 0, 0);
        c->line = s->lineno;
        emit(c, OP_SERVE, func_index_for(s->name), 0);
        break;
    case S_FOR: {
        int id = c->chunk->niter++;
        int slot = write_slot(c, s->name);
        compile_expr(c, s->expr);
        c->line = s->lineno;
        int setup = emit(c, OP_FOR_SETUP, id, 0);
        int loop_start = c->chunk->ncode;
        emit(c, OP_FOR_NEXT, id, slot);
        int jump_false = emit(c, OP_JUMP_IF_FALSE, 0, 0);
        if (compile_loop_depth >= MAX_COMPILE_LOOPS) die("loops nested too deeply");
        int li = compile_loop_depth++;
        memset(&compile_loops[li], 0, sizeof(compile_loops[li]));
        compile_loops[li].continue_target = loop_start;
        compile_loops[li].try_depth = c->try_depth;
        compile_loops[li].for_id = id;
        compile_stmts(c, s->body, s->nbody);
        compile_loop_depth--;
        c->line = s->lineno;
        emit(c, OP_JUMP, loop_start, 0);
        int end_ip = c->chunk->ncode;
        c->chunk->code[setup].arg2 = end_ip;
        c->chunk->code[jump_false].arg = end_ip;
        for (int k = 0; k < compile_loops[li].nbreak; k++)
            c->chunk->code[compile_loops[li].break_jumps[k]].arg = end_ip;
        break;
    }
    case S_BREAK:
    case S_CONTINUE: {
        if (compile_loop_depth == 0) die("break/continue outside a loop");
        int li = compile_loop_depth - 1;
        for (int k = compile_loops[li].try_depth; k < c->try_depth; k++)
            emit(c, OP_TRY_POP, 0, 0);
        if (s->kind == S_BREAK && compile_loops[li].for_id >= 0)
            emit(c, OP_FOR_END, compile_loops[li].for_id, 0);
        int jump = emit(c, OP_JUMP, 0, 0);
        if (s->kind == S_BREAK) {
            if (compile_loops[li].nbreak >= 256) die("too many break statements in one loop");
            compile_loops[li].break_jumps[compile_loops[li].nbreak++] = jump;
        } else if (compile_loops[li].continue_target >= 0) {
            c->chunk->code[jump].arg = compile_loops[li].continue_target;
        } else {
            if (compile_loops[li].ncontinue >= 256) die("too many continue statements in one loop");
            compile_loops[li].continue_jumps[compile_loops[li].ncontinue++] = jump;
        }
        break;
    }
    case S_TRY: {
        int error_slot = s->name[0] ? write_slot(c, s->name) : -1;
        int push = emit(c, OP_TRY_PUSH, 0, error_slot);
        c->try_depth++;
        compile_stmts(c, s->body, s->nbody);
        c->try_depth--;
        c->line = s->lineno;
        emit(c, OP_TRY_POP, 0, 0);
        int jump_end = emit(c, OP_JUMP, 0, 0);
        c->chunk->code[push].arg = c->chunk->ncode;
        compile_stmts(c, s->else_body, s->nelse);
        c->chunk->code[jump_end].arg = c->chunk->ncode;
        break;
    }
    }
}
static void compile_stmts(Compiler *c, Stmt **stmts, int nstmts) {
    for (int i = 0; i < nstmts; i++) compile_stmt(c, stmts[i]);
}
static Chunk *compile_program(Stmt **program, int nprogram) {
    collect_globals(program, nprogram);
    Chunk *chunk = new_chunk();
    Compiler c;
    memset(&c, 0, sizeof(c));
    c.chunk = chunk;
    compile_stmts(&c, program, nprogram);
    c.line = nprogram > 0 ? program[nprogram - 1]->lineno : 0;
    emit(&c, OP_HALT, 0, 0);
    return chunk;
}

/* ---- the VM ---- */
static Value *vm_stack = NULL;
static int vm_sp = 0, vm_cap = 0;
static void vm_stack_grow(void) {
    int cap = vm_cap ? vm_cap * 2 : 256;
    Value *grown = realloc(vm_stack, sizeof(Value) * cap);
    if (!grown) die("out of memory");
    vm_stack = grown;
    vm_cap = cap;
}
static inline void vm_push(Value v) {
    if (vm_sp == vm_cap) vm_stack_grow();
    vm_stack[vm_sp++] = v;
}
static inline Value vm_pop(void) { return vm_stack[--vm_sp]; }

#define PLAIN_NUM(v) (((v).bits & V_QNAN) != V_QNAN)

typedef struct {
    Value snapshot;
    int index;
    int active;
} Iterator;
typedef struct {
    int slot;
    int defined;
    Value value;
} SavedSlot;


static Value vm_run(Chunk *chunk);
/* Call a compiled function. Takes ownership of every argument value. */
static Value vm_call_function(Func *f, Value *args, int argc) {
    if (!f->defined) dief("unknown name", f->name);
    if (f->variadic ? argc < f->arity - 1 : argc != f->arity) {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 f->variadic
                     ? "function '%s' needs at least %d argument(s), got %d"
                     : "function '%s' needs %d argument(s), got %d",
                 f->name, f->variadic ? f->arity - 1 : f->arity, argc);
        die(buf);
    }
    if (call_depth >= MAX_DEPTH)
        die("function calls nested too deeply");
    Chunk *callee = f->chunk;
    int nw = callee->nwrite;
    SavedSlot small_saved[16];
    SavedSlot *saved = nw <= 16 ? small_saved
        : malloc(sizeof(SavedSlot) * nw);
    if (!saved) die("out of memory");
    for (int i = 0; i < nw; i++) {
        int slot = callee->write_slots[i];
        saved[i].slot = slot;
        saved[i].defined = slots[slot].defined;
        saved[i].value = slots[slot].defined
            ? clone_value(slots[slot].value) : make_num(0);
    }
    /* Lexical locals start fresh: copy the module value of the same
     * name when there is one (so let x be x + 1 and mutating a
     * top-level list work on a local shadow), else undefined.
     * Parameters are overwritten with arguments right after. */
    for (int i = 0; i < nw; i++) {
        int slot = callee->write_slots[i];
        int module_slot = callee->write_module[i];
        Slot *sl = &slots[slot];
        if (sl->defined) { free_value(sl->value); sl->defined = 0; ndefined--; }
        sl->value = make_num(0);
        if (module_slot >= 0 && slots[module_slot].defined)
            store_slot(slot, clone_value(slots[module_slot].value));
    }
    int fixed = f->variadic ? f->arity - 1 : argc;
    for (int i = 0; i < fixed; i++)
        store_slot(callee->param_slots[i], args[i]);
    if (f->variadic) {
        Value rest = make_list();
        for (int i = fixed; i < argc; i++) {
            list_push(v_list(rest), args[i]);
            free_value(args[i]);
        }
        store_slot(callee->param_slots[fixed], rest);
    }
    push_call_frame(f->name);
    call_depth++;
    Value result = vm_run(callee);
    call_depth--;
    pop_call_frame();
    for (int i = 0; i < nw; i++) {
        if (saved[i].slot < 0) continue; /* global: keep new value */
        Slot *sl = &slots[saved[i].slot];
        if (sl->defined) free_value(sl->value);
        if (sl->defined && !saved[i].defined) ndefined--;
        if (!sl->defined && saved[i].defined) ndefined++;
        sl->defined = saved[i].defined;
        sl->value = saved[i].value;
    }
    if (saved != small_saved) free(saved);
    return result;
}
static Value vm_website_handler(const char *name, Value request) {
    Func *f = find_func(name);
    if (!f) dief("unknown name", name);
    return vm_call_function(f, &request, 1);
}

static Value vm_run(Chunk *chunk) {
    int base = vm_sp;
    Iterator *iters = chunk->niter
        ? calloc(chunk->niter, sizeof(Iterator)) : NULL;
    long long *repeats = chunk->nrepeat
        ? calloc(chunk->nrepeat, sizeof(long long)) : NULL;
    if ((chunk->niter && !iters) || (chunk->nrepeat && !repeats))
        die("out of memory");
    Instr *code = chunk->code;
    volatile int ip = 0;
    Value result = make_num(0);

    for (;;) {
        Instr *in = &code[ip++];
        cur_line = in->line;
        cur_col = in->col > 0 ? in->col : 1;
        cur_file = source_files[in->file_idx];
        switch (in->op) {
        case OP_CONST: {
            Value v = chunk->consts[in->arg];
            vm_push(PLAIN_NUM(v) ? v : clone_value(v));
            break;
        }
        case OP_NULL:
            vm_push(make_null());
            break;
        case OP_LOAD: {
            Slot *sl = need_slot(in->arg);
            Value v = sl->value;
            vm_push(PLAIN_NUM(v) ? v : clone_value(v));
            break;
        }
        case OP_STORE: {
            Value v = vm_pop();
            Slot *sl = &slots[in->arg];
            if (sl->defined && PLAIN_NUM(sl->value)) {
                sl->value = v; /* plain number: nothing to free */
            } else {
                store_slot(in->arg, v);
            }
            break;
        }
        case OP_APPEND_SLOT: {
            Value rhs = vm_pop();
            Slot *sl = need_slot(in->arg);
            if (PLAIN_NUM(sl->value) && PLAIN_NUM(rhs)) {
                sl->value = make_num(checked_arith(v_num(sl->value) + v_num(rhs), v_num(sl->value), v_num(rhs)));
                break;
            }
            if (v_kind(sl->value) == VK_STR && v_str(sl->value) && STR_HDR(v_str(sl->value))->refs == 1) {
                if (v_kind(rhs) == VK_STR && v_str(rhs)) {
                    str_append_inplace(&sl->value, v_str(rhs), STR_HDR(v_str(rhs))->len);
                } else {
                    char *sb = value_to_text(&rhs);
                    str_append_inplace(&sl->value, sb, strlen(sb));
                    free(sb);
                }
                free_value(rhs);
                break;
            }
            Value r = apply_op("+", sl->value, rhs);
            free_value(rhs);
            store_slot(in->arg, r);
            break;
        }
        case OP_ASK:
            store_slot(in->arg, read_ask_value());
            break;
        case OP_SHOW: {
            Value v = vm_pop();
            if (in->arg) printf(" ");
            print_value(&v);
            free_value(v);
            break;
        }
        case OP_SHOW_END:
            printf("\n");
            fflush(stdout);
            break;
        case OP_ADD_TO: {
            Value v = vm_pop();
            Slot *sl = need_slot(in->arg);
            op_add(&sl->value, sl->name, v);
            break;
        }
        case OP_REMOVE: {
            Value idx = in->arg2 == 0 ? vm_pop() : make_num(0);
            Slot *sl = need_slot(in->arg);
            op_remove(&sl->value, sl->name, in->arg2, idx);
            break;
        }
        case OP_SET_ITEM: {
            Value v = vm_pop();
            Value idx = vm_pop();
            Slot *sl = need_slot(in->arg);
            op_set_item(&sl->value, sl->name, idx, v);
            break;
        }
        case OP_SET_FIELD: {
            Value v = vm_pop();
            Value keyv = vm_pop();
            Slot *sl = need_slot(in->arg);
            op_set_field(&sl->value, sl->name, keyv, v);
            break;
        }
        case OP_REMOVE_FIELD: {
            Value keyv = vm_pop();
            Slot *sl = need_slot(in->arg);
            op_remove_field(&sl->value, sl->name, keyv);
            break;
        }
        case OP_WRITE: {
            Value pathv = vm_pop();
            Value v = vm_pop();
            op_write(v, pathv, in->arg);
            break;
        }
        case OP_DEF_FUNC: {
            FuncDef *def = &func_defs[in->arg];
            Func *f = funcs[func_index_for(def->name)];
            f->arity = def->arity;
            f->variadic = def->variadic;
            for (int k = 0; k < def->arity; k++)
                strcpy(f->params[k], def->params[k]);
            f->chunk = def->chunk;
            f->defined = 1;
            break;
        }
        case OP_CHECK_FUNC:
            if (!funcs[in->arg]->defined)
                dief("unknown name", funcs[in->arg]->name);
            break;
        case OP_CALL: {
            Func *f = funcs[in->arg];
            int argc = in->arg2;
            Value *args = malloc(sizeof(Value) * (argc > 0 ? argc : 1));
            if (!args) die("out of memory");
            for (int i = 0; i < argc; i++)
                args[i] = vm_stack[vm_sp - argc + i];
            vm_sp -= argc;
            Value r = vm_call_function(f, args, argc);
            free(args);
            vm_push(r);
            break;
        }
        case OP_SERVE: {
            Func *f = funcs[in->arg];
            check_website_handler(f, f->name);
            Value host = vm_pop();
            Value port = vm_pop();
            serve_website(port, host, f->name, vm_website_handler);
            break;
        }
        case OP_POP: {
            Value v = vm_pop();
            free_value(v);
            break;
        }
        case OP_RETURN:
            result = vm_pop();
            goto done;
        case OP_HALT:
            goto done;
        case OP_DIE_GIVE:
            die("give outside a function");
            break;
        case OP_STORE_GLOBAL: {
            Value v = vm_pop();
            slots[in->arg].is_global = 1;
            store_slot(in->arg, v);
            break;
        }
        case OP_WAIT: {
            Value v = vm_pop();
            if (v_kind(v) != VK_NUM) die("wait needs a number of seconds");
            if (v_num(v) < 0) die("wait needs a number of seconds that is 0 or more");
            double seconds = v_num(v);
            free_value(v);
            struct timespec ts;
            ts.tv_sec = (time_t)seconds;
            ts.tv_nsec = (long)((seconds - (double)ts.tv_sec) * 1e9);
            while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
            break;
        }
        case OP_EXIT: {
            int code = 0;
            if (in->arg) {
                Value v = vm_pop();
                code = exit_code_from_value(v);
                free_value(v);
            }
            upi_fail(code);
        }
        case OP_JUMP:
            ip = in->arg;
            break;
        case OP_JUMP_IF_FALSE: {
            Value v = vm_pop();
            int keep;
            if (PLAIN_NUM(v)) keep = v_num(v) != 0;
            else { keep = truthy(&v); free_value(v); }
            if (!keep) ip = in->arg;
            break;
        }
        case OP_JUMP_IF_TRUE: {
            Value v = vm_pop();
            int keep;
            if (PLAIN_NUM(v)) keep = v_num(v) != 0;
            else { keep = truthy(&v); free_value(v); }
            if (keep) ip = in->arg;
            break;
        }
        case OP_TRUTHY: {
            Value v = vm_pop();
            int t;
            if (PLAIN_NUM(v)) t = v_num(v) != 0;
            else { t = truthy(&v); free_value(v); }
            vm_push(make_num(t));
            break;
        }
        case OP_TRY_PUSH: {
            TryHandler *handler = calloc(1, sizeof(TryHandler));
            if (!handler) die("out of memory");
            handler->call_depth = call_depth;
            handler->call_stack_depth = call_stack_depth;
            handler->vm_sp = vm_sp;
            /* Copy jump target/error slot into the heap handler:
             * locals like `in` are indeterminate after longjmp. */
            handler->vm_ip = in->arg;
            handler->error_slot = in->arg2;
            handler->next = try_top;
            try_top = handler;
            if (setjmp(handler->buf) != 0) {
                TryHandler *caught = try_top;
                try_top = caught->next;
                while (vm_sp > caught->vm_sp) free_value(vm_pop());
                call_depth = caught->call_depth;
                call_stack_depth = caught->call_stack_depth;
                returning = 0;
                loop_break = 0; loop_continue = 0;
                if (caught->error_slot >= 0)
                    store_slot(caught->error_slot,
                               make_str(caught->message));
                ip = caught->vm_ip;
                free(caught);
            }
            break;
        }
        case OP_TRY_POP: {
            if (try_top) {
                TryHandler *handler = try_top;
                try_top = handler->next;
                free(handler);
            }
            break;
        }
        case OP_FOR_END: {
            Iterator *it = &iters[in->arg];
            if (it->active) {
                free_value(it->snapshot);
                it->active = 0;
            }
            break;
        }
        case OP_REPEAT_SETUP:
            repeats[in->arg] = op_repeat_count(vm_pop());
            if (repeats[in->arg] == 0) ip = in->arg2;
            break;
        case OP_REPEAT_NEXT:
            if (--repeats[in->arg] > 0) ip = in->arg2;
            break;
        case OP_FOR_SETUP: {
            if (iters[in->arg].active) {
                free_value(iters[in->arg].snapshot);
                iters[in->arg].active = 0;
            }
            Value snapshot = op_for_snapshot(vm_pop());
            iters[in->arg].snapshot = snapshot;
            iters[in->arg].index = 0;
            iters[in->arg].active = 1;
            if (v_list(snapshot)->n == 0) {
                free_value(snapshot);
                iters[in->arg].active = 0;
                ip = in->arg2;
            }
            break;
        }
        case OP_FOR_NEXT: {
            Iterator *it = &iters[in->arg];
            if (it->index < v_list(it->snapshot)->n) {
                store_slot(in->arg2,
                           clone_value(v_list(it->snapshot)->items[it->index++]));
                vm_push(make_num(1));
            } else {
                free_value(it->snapshot);
                it->active = 0;
                vm_push(make_num(0));
            }
            break;
        }
        case OP_BUILD_LIST: {
            int n = in->arg;
            int at = vm_sp - n;
            Value out = make_list();
            for (int i = 0; i < n; i++)
                list_push_owned(v_list(out), vm_stack[at + i]);
            vm_sp = at;
            vm_push(out);
            break;
        }
        case OP_BUILD_RECORD: {
            int n = in->arg;
            int at = vm_sp - 2 * n;
            Value out = make_record();
            for (int i = 0; i < n; i++) {
                Value key = vm_stack[at + 2 * i];
                record_set_owned(v_rec(out), v_str(key),
                                 vm_stack[at + 2 * i + 1]);
                free_value(key);
            }
            vm_sp = at;
            vm_push(out);
            break;
        }
        case OP_BUILTIN: {
            int argc = in->arg2 & 0xff;
            int unit = in->arg2 >> 8;
            static const double factors[] = {1, 60, 3600, 86400, 604800};
            Value args[3];
            for (int i = 0; i < argc; i++)
                args[i] = vm_stack[vm_sp - argc + i];
            vm_sp -= argc;
            vm_push(eval_builtin_values(builtin_names[in->arg], args, argc,
                                        unit ? factors[unit - 1] : 0));
            break;
        }
        case OP_NEG: {
            Value v = vm_pop();
            if (!PLAIN_NUM(v))
                die("cannot negate text, a list, a record, a date/time, or nothing");
            vm_push(make_num(-v_num(v)));
            break;
        }
        case OP_PLUS: {
            Value v = vm_pop();
            if (!PLAIN_NUM(v)) die("unary + needs a number");
            vm_push(make_num(v_num(v)));
            break;
        }
        case OP_NOT: {
            Value v = vm_pop();
            int t;
            if (PLAIN_NUM(v)) t = v_num(v) != 0;
            else { t = truthy(&v); free_value(v); }
            vm_push(make_num(!t));
            break;
        }
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
        case OP_EQ: case OP_NE: case OP_GT: case OP_LT:
        case OP_GE: case OP_LE: {
            Value b = vm_pop();
            Value a = vm_pop();
            Value r;
            if (PLAIN_NUM(a) && PLAIN_NUM(b)) {
                switch (in->op) {
                case OP_ADD: r = make_num(checked_arith(v_num(a) + v_num(b), v_num(a), v_num(b))); break;
                case OP_SUB: r = make_num(checked_arith(v_num(a) - v_num(b), v_num(a), v_num(b))); break;
                case OP_MUL: r = make_num(checked_arith(v_num(a) * v_num(b), v_num(a), v_num(b))); break;
                case OP_DIV:
                    if (v_num(b) == 0) die("division by zero");
                    r = make_num(checked_arith(v_num(a) / v_num(b), v_num(a), v_num(b)));
                    break;
                case OP_MOD:
                    if (v_num(b) == 0) die("division by zero");
                    r = make_num(checked_arith(fmod(v_num(a), v_num(b)), v_num(a), v_num(b)));
                    break;
                case OP_EQ: r = make_num(v_num(a) == v_num(b)); break;
                case OP_NE: r = make_num(v_num(a) != v_num(b)); break;
                case OP_GT: r = make_num(v_num(a) > v_num(b)); break;
                case OP_LT: r = make_num(v_num(a) < v_num(b)); break;
                case OP_GE: r = make_num(v_num(a) >= v_num(b)); break;
                default: r = make_num(v_num(a) <= v_num(b)); break;
                }
                vm_push(r);
                break;
            } else {
                const char *op = in->op == OP_ADD ? "+" :
                    in->op == OP_SUB ? "-" : in->op == OP_MUL ? "*" :
                    in->op == OP_DIV ? "/" : in->op == OP_MOD ? "%" :
                    in->op == OP_EQ ? "==" : in->op == OP_NE ? "!=" :
                    in->op == OP_GT ? ">" : in->op == OP_LT ? "<" :
                    in->op == OP_GE ? ">=" : "<=";
                r = apply_op(op, a, b);
            }
            free_value(a);
            free_value(b);
            vm_push(r);
            break;
        }
        case OP_AND: case OP_OR: {
            Value b = vm_pop();
            Value a = vm_pop();
            Value r = apply_op(in->op == OP_AND ? "and" : "or", a, b);
            free_value(a);
            free_value(b);
            vm_push(r);
            break;
        }
        case OP_CONTAINS: case OP_STARTS: case OP_ENDS: case OP_MATCHES: {
            Value b = vm_pop();
            Value a = vm_pop();
            Value r = binary_special(in->op == OP_CONTAINS ? "contains" :
                                     in->op == OP_STARTS ? "starts" :
                                     in->op == OP_ENDS ? "ends" : "matches",
                                     a, b);
            free_value(a);
            free_value(b);
            vm_push(r);
            break;
        }
        }
    }
done:
    if (iters) {
        for (int i = 0; i < chunk->niter; i++)
            if (iters[i].active) free_value(iters[i].snapshot);
        free(iters);
    }
    free(repeats);
    while (vm_sp > base) free_value(vm_pop());
    return result;
}

/* ---- packages and modules (native only) ----
 * A program loads a package or another Upi file with a top-level
 *   use "greet"
 * line. "greet" resolves, in order, to upi_modules/greet (the main
 * file named by its upi-package.json), ./greet.upi next to the
 * including file, ./greet.upi, and stdlib/greet.upi. A name with a
 * slash or a .upi suffix is a plain relative file path. Each file is
 * included once, so cycles and repeated use lines are harmless.
 *
 * The package manager is deliberately small and local for now:
 *   upi init [name]        create upi.json and main.upi
 *   upi install <source>   install from a local package directory, a
 *                          Git URL (https://, http://, file://, with
 *                          optional #ref), or by name from
 *                          $UPI_REGISTRY (default ./registry); copies
 *                          into ./upi_modules, records the dependency
 *                          in ./upi.json, and writes upi-lock.json
 *   upi install            reinstall from upi-lock.json and verify
 *                          commit SHA and content SHA-256
 *   upi packages           list installed packages
 *   upi remove <name>      remove from ./upi_modules and ./upi.json
 * A package is a directory with upi-package.json
 * ({"name": "greet", "version": "0.1.0", "main": "greet.upi"}) and
 * its .upi files. There is no central registry; Git URLs are cloned
 * with the system git binary. Integrity is the lockfile hash. */

static int path_join(char *out, size_t cap, const char *a, const char *b) {
    int n;
    if (!a[0] || !strcmp(a, "."))
        n = snprintf(out, cap, "%s", b);
    else if (a[strlen(a) - 1] == '/')
        n = snprintf(out, cap, "%s%s", a, b);
    else
        n = snprintf(out, cap, "%s/%s", a, b);
    return n >= 0 && (size_t)n < cap;
}
static int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}
static int dir_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}
static int read_small_file(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, cap - 1, f);
    int more = fgetc(f) != EOF;
    fclose(f);
    if (more) return 0;
    buf[n] = 0;
    return 1;
}
/* Extract a top-level "field": "value" string from a small JSON file.
 * Manifests are tiny and machine-written; this is not a JSON parser. */
static int manifest_field(const char *path, const char *field,
                          char *out, size_t cap) {
    char text[8192];
    if (!read_small_file(path, text, sizeof(text))) return 0;
    char needle[128];
    snprintf(needle, sizeof(needle), "\"%s\"", field);
    const char *at = strstr(text, needle);
    if (!at) return 0;
    at += strlen(needle);
    while (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r') at++;
    if (*at != ':') return 0;
    at++;
    while (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r') at++;
    if (*at != '"') return 0;
    at++;
    size_t n = 0;
    while (*at && *at != '"') {
        if (*at == '\\' && at[1]) at++;
        if (n + 1 >= cap) return 0;
        out[n++] = *at++;
    }
    if (*at != '"') return 0;
    out[n] = 0;
    return 1;
}
static int valid_package_name(const char *name) {
    if (!name[0] || strlen(name) > 100) return 0;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (!isalnum(*p) && !strchr("-_.", *p)) return 0;
    return 1;
}
static int valid_version_text(const char *v) {
    if (!v[0] || strlen(v) > 63) return 0;
    for (const unsigned char *p = (const unsigned char *)v; *p; p++)
        if (!isalnum(*p) && !strchr("-_.+", *p)) return 0;
    return 1;
}
static int mkdir_p(const char *path) {
    char tmp[1024];
    if (strlen(path) >= sizeof(tmp)) return 0;
    strcpy(tmp, path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    mkdir(tmp, 0777);
    return dir_exists(path);
}
static int copy_one_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return 0;
    FILE *out = fopen(dst, "wb");
    if (!out) { fclose(in); return 0; }
    char buf[8192];
    size_t n;
    long total = 0;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        total += (long)n;
        if (total > 4 * 1024 * 1024) { ok = 0; break; }
        if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
    }
    if (ferror(in)) ok = 0;
    fclose(in);
    if (fclose(out) != 0) ok = 0;
    return ok;
}
static int copy_package_dir(const char *src, const char *dst, int depth,
                            int *count) {
    if (depth > 8 || *count > 512) return 0;
    if (!mkdir_p(dst)) return 0;
    DIR *dir = opendir(src);
    if (!dir) return 0;
    struct dirent *entry;
    int ok = 1;
    while (ok && (entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        if (!strcmp(entry->d_name, "upi_modules") ||
            !strcmp(entry->d_name, ".git"))
            continue;
        char from[1024], to[1024];
        if (!path_join(from, sizeof(from), src, entry->d_name) ||
            !path_join(to, sizeof(to), dst, entry->d_name)) { ok = 0; break; }
        struct stat st;
        if (lstat(from, &st) != 0) { ok = 0; break; }
        if (S_ISLNK(st.st_mode)) { ok = 0; break; } /* never follow links */
        if (S_ISDIR(st.st_mode)) {
            ok = copy_package_dir(from, to, depth + 1, count);
        } else if (S_ISREG(st.st_mode)) {
            (*count)++;
            ok = copy_one_file(from, to);
        } else {
            ok = 0;
        }
    }
    closedir(dir);
    return ok;
}
static int delete_package_dir(const char *path, int depth) {
    if (depth > 8) return 0;
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return unlink(path) == 0;
    DIR *dir = opendir(path);
    if (!dir) return 0;
    struct dirent *entry;
    int ok = 1;
    while ((entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        char child[1024];
        if (!path_join(child, sizeof(child), path, entry->d_name)) {
            ok = 0;
            continue;
        }
        if (!delete_package_dir(child, depth + 1)) ok = 0;
    }
    closedir(dir);
    return rmdir(path) == 0 && ok;
}

#define MAX_DEPS 128
typedef struct { char name[128]; char version[64]; } Dep;
static char project_name[128] = "app";
static Dep project_deps[MAX_DEPS];
static int n_project_deps = 0;

static void read_project_manifest(void) {
    n_project_deps = 0;
    strcpy(project_name, "app");
    char name[128];
    if (manifest_field("upi.json", "name", name, sizeof(name)) &&
        valid_package_name(name))
        strcpy(project_name, name);
    char text[8192];
    if (!read_small_file("upi.json", text, sizeof(text))) return;
    const char *at = strstr(text, "\"dependencies\"");
    if (!at) return;
    at = strchr(at, '{');
    if (!at) return;
    at++;
    while (*at && *at != '}' && n_project_deps < MAX_DEPS) {
        while (*at && *at != '"' && *at != '}') at++;
        if (*at != '"') break;
        char key[128], value[64];
        size_t n = 0;
        at++;
        while (*at && *at != '"' && n + 1 < sizeof(key)) key[n++] = *at++;
        key[n] = 0;
        if (*at != '"') break;
        at++;
        while (*at && *at != '"' && *at != '}') at++;
        if (*at != '"') break;
        n = 0;
        at++;
        while (*at && *at != '"' && n + 1 < sizeof(value)) value[n++] = *at++;
        value[n] = 0;
        if (*at != '"') break;
        at++;
        if (valid_package_name(key) && valid_version_text(value)) {
            strcpy(project_deps[n_project_deps].name, key);
            strcpy(project_deps[n_project_deps].version, value);
            n_project_deps++;
        }
    }
}
static int write_project_manifest(void) {
    FILE *f = fopen("upi.json", "w");
    if (!f) return 0;
    fprintf(f, "{\n  \"name\": \"%s\",\n  \"version\": \"0.1.0\",\n"
               "  \"dependencies\": {", project_name);
    for (int i = 0; i < n_project_deps; i++)
        fprintf(f, "%s\n    \"%s\": \"%s\"", i ? "," : "",
                project_deps[i].name, project_deps[i].version);
    fprintf(f, "%s}\n}\n", n_project_deps ? "\n  " : "");
    return fclose(f) == 0;
}
static void set_dependency(const char *name, const char *version) {
    for (int i = 0; i < n_project_deps; i++) {
        if (!strcmp(project_deps[i].name, name)) {
            strcpy(project_deps[i].version, version);
            return;
        }
    }
    if (n_project_deps < MAX_DEPS) {
        strcpy(project_deps[n_project_deps].name, name);
        strcpy(project_deps[n_project_deps].version, version);
        n_project_deps++;
    }
}
static void remove_dependency(const char *name) {
    for (int i = 0; i < n_project_deps; i++) {
        if (!strcmp(project_deps[i].name, name)) {
            memmove(&project_deps[i], &project_deps[i + 1],
                    sizeof(Dep) * (n_project_deps - i - 1));
            n_project_deps--;
            return;
        }
    }
}

static int cmd_init(const char *name) {
    if (file_exists("upi.json")) {
        fprintf(stderr, "error: upi.json already exists\n");
        return 1;
    }
    read_project_manifest();
    if (name) {
        if (!valid_package_name(name)) {
            fprintf(stderr, "error: bad project name '%s'\n", name);
            return 1;
        }
        strcpy(project_name, name);
    }
    if (!write_project_manifest()) {
        fprintf(stderr, "error: cannot write upi.json\n");
        return 1;
    }
    if (!file_exists("main.upi")) {
        FILE *f = fopen("main.upi", "w");
        if (!f) {
            fprintf(stderr, "error: cannot write main.upi\n");
            return 1;
        }
        fprintf(f, "show \"Hello from Upi\"\n");
        fclose(f);
    }
    printf("created upi.json and main.upi for '%s'\n", project_name);
    printf("run it with: upi main.upi\n");
    return 0;
}

#include "upi_packages.inc"

static int cmd_packages(void) {
    DIR *dir = opendir("upi_modules");
    if (!dir) {
        printf("no packages installed\n");
        return 0;
    }
    char names[MAX_DEPS][128];
    char versions[MAX_DEPS][64];
    int n = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && n < MAX_DEPS) {
        if (entry->d_name[0] == '.') continue;
        char manifest[1024];
        char pkg_dir[1024];
        if (!path_join(pkg_dir, sizeof(pkg_dir), "upi_modules",
                       entry->d_name) ||
            !path_join(manifest, sizeof(manifest), pkg_dir,
                       "upi-package.json"))
            continue;
        if (!file_exists(manifest)) continue;
        if (!manifest_field(manifest, "name", names[n], sizeof(names[n])))
            snprintf(names[n], sizeof(names[n]), "%.127s", entry->d_name);
        if (!manifest_field(manifest, "version", versions[n],
                            sizeof(versions[n])))
            strcpy(versions[n], "0.0.0");
        n++;
    }
    closedir(dir);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (strcmp(names[j], names[i]) < 0) {
                char tmp_name[128], tmp_version[64];
                strcpy(tmp_name, names[i]);
                strcpy(names[i], names[j]);
                strcpy(names[j], tmp_name);
                strcpy(tmp_version, versions[i]);
                strcpy(versions[i], versions[j]);
                strcpy(versions[j], tmp_version);
            }
    if (n == 0) printf("no packages installed\n");
    for (int i = 0; i < n; i++) printf("%s %s\n", names[i], versions[i]);
    return 0;
}

static int cmd_remove(const char *name) {
    if (!valid_package_name(name)) {
        fprintf(stderr, "error: bad package name '%s'\n", name);
        return 1;
    }
    char dest[1024];
    if (!path_join(dest, sizeof(dest), "upi_modules", name) ||
        !dir_exists(dest)) {
        fprintf(stderr, "error: package '%s' is not installed\n", name);
        return 1;
    }
    if (!delete_package_dir(dest, 0)) {
        fprintf(stderr, "error: could not remove '%s'\n", name);
        return 1;
    }
    read_project_manifest();
    remove_dependency(name);
    write_project_manifest();
    read_lockfile();
    remove_lock(name);
    write_lockfile();
    printf("removed %s\n", name);
    return 0;
}

/* Returns an exit code, or -1 when argv is not a package command.
 * Unused in a UPI_NO_MAIN library build. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((unused))
#endif
static int package_command(int argc, char **argv) {
    if (argc < 2) return -1;
    if (!strcmp(argv[1], "init")) {
        if (argc > 3) {
            fprintf(stderr, "error: usage: upi init [name]\n");
            return 1;
        }
        return cmd_init(argc > 2 ? argv[2] : NULL);
    }
    if (!strcmp(argv[1], "install") || !strcmp(argv[1], "add")) {
        if (argc == 2) return cmd_install(NULL);
        if (argc != 3) {
            fprintf(stderr,
                    "error: usage: upi install [package-path-or-git-url]\n");
            return 1;
        }
        return cmd_install(argv[2]);
    }
    if (!strcmp(argv[1], "packages") ||
        (!strcmp(argv[1], "list") && argc == 2))
        return cmd_packages();
    if (!strcmp(argv[1], "remove") || !strcmp(argv[1], "uninstall")) {
        if (argc != 3) {
            fprintf(stderr, "error: usage: upi remove <name>\n");
            return 1;
        }
        return cmd_remove(argv[2]);
    }
    return -1;
}

/* ---- program loading with use "..." includes ---- */
#define MAX_INCLUDED 128
static char included_files[MAX_INCLUDED][4096];
static int n_included_files = 0;

static void dir_of(const char *path, char *out, size_t cap) {
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(out, cap, ".");
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n == 0) n = 1;
    if (n >= cap) n = cap - 1;
    memcpy(out, path, n);
    out[n] = 0;
}
static int resolve_use(const char *name, const char *from_dir,
                       char *out, size_t cap) {
    char candidate[1024];
    int is_path = strchr(name, '/') != NULL ||
                  (strlen(name) > 4 &&
                   !strcmp(name + strlen(name) - 4, ".upi"));
    if (is_path) {
        if (file_exists(name)) {
            snprintf(out, cap, "%s", name);
            return 1;
        }
        if (path_join(candidate, sizeof(candidate), from_dir, name) &&
            file_exists(candidate)) {
            snprintf(out, cap, "%s", candidate);
            return 1;
        }
        return 0;
    }
    if (!valid_package_name(name)) return 0;
    /* upi_modules/<name>, main file from its manifest */
    char pkg_dir[1024], manifest[1024], main_file[256];
    if (path_join(pkg_dir, sizeof(pkg_dir), "upi_modules", name) &&
        path_join(manifest, sizeof(manifest), pkg_dir,
                  "upi-package.json") &&
        file_exists(manifest)) {
        if (!manifest_field(manifest, "main", main_file,
                            sizeof(main_file)))
            strcpy(main_file, "main.upi");
        if (main_file[0] != '/' && !strstr(main_file, "..") &&
            path_join(candidate, sizeof(candidate), pkg_dir, main_file) &&
            file_exists(candidate)) {
            snprintf(out, cap, "%s", candidate);
            return 1;
        }
    }
    char file_name[600];
    snprintf(file_name, sizeof(file_name), "%s.upi", name);
    const char *bases[4];
    char module_base[1024];
    path_join(module_base, sizeof(module_base), "upi_modules", name);
    bases[0] = module_base;
    bases[1] = from_dir;
    bases[2] = ".";
    bases[3] = "stdlib";
    for (int i = 0; i < 4; i++) {
        if (path_join(candidate, sizeof(candidate), bases[i], file_name) &&
            file_exists(candidate)) {
            snprintf(out, cap, "%s", candidate);
            return 1;
        }
        if (i == 0 &&
            path_join(candidate, sizeof(candidate), bases[i], "main.upi") &&
            file_exists(candidate)) {
            snprintf(out, cap, "%s", candidate);
            return 1;
        }
    }
    /* Installed layout: <prefix>/bin/upi finds
     * <prefix>/share/upi/stdlib without any environment variable
     * (Linux /proc/self/exe; other systems can set UPI_HOME). */
    {
        char exe[1024];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if (n > 0) {
            exe[n] = 0;
            char *slash = strrchr(exe, '/');
            if (slash) {
                *slash = 0;
                char stdlib_dir[1024];
                if (path_join(stdlib_dir, sizeof(stdlib_dir), exe,
                              "../share/upi/stdlib") &&
                    path_join(candidate, sizeof(candidate), stdlib_dir,
                              file_name) &&
                    file_exists(candidate)) {
                    snprintf(out, cap, "%s", candidate);
                    return 1;
                }
            }
        }
    }
    const char *home = getenv("UPI_HOME");
    if (home && home[0]) {
        char stdlib_dir[1024];
        if (path_join(stdlib_dir, sizeof(stdlib_dir), home, "stdlib") &&
            path_join(candidate, sizeof(candidate), stdlib_dir,
                      file_name) &&
            file_exists(candidate)) {
            snprintf(out, cap, "%s", candidate);
            return 1;
        }
    }
    return 0;
}

static void load_program_stream(FILE *in, const char *path, int depth);

static void load_program_file(const char *path, int depth) {
    if (depth > 16) {
        fprintf(stderr, "error: use includes nested too deeply at '%s'\n",
                path);
        upi_fail(1);
    }
    char canonical[4096];
    if (!realpath(path, canonical))
        snprintf(canonical, sizeof(canonical), "%s", path);
    for (int i = 0; i < n_included_files; i++)
        if (!strcmp(included_files[i], canonical)) return; /* once only */
    if (n_included_files >= MAX_INCLUDED) {
        fprintf(stderr, "error: too many included files (limit %d)\n",
                MAX_INCLUDED);
        upi_fail(1);
    }
    strcpy(included_files[n_included_files++], canonical);
    FILE *in = fopen(path, "r");
    if (!in) {
        fprintf(stderr, "error: cannot open '%s'\n", path);
        upi_fail(1);
    }
    load_program_stream(in, path, depth);
    fclose(in);
}

static void load_program_stream(FILE *in, const char *path, int depth) {
    char from_dir[1024];
    dir_of(path, from_dir, sizeof(from_dir));
    int lineno = 0;
    for (;;) {
        size_t cap = 256, len = 0;
        char *buf = malloc(cap);
        if (!buf) {
            fprintf(stderr, "error: out of memory\n");
            upi_fail(1);
        }
        int c, saw = 0;
        while ((c = fgetc(in)) != EOF) {
            saw = 1;
            if (c == '\n') break;
            if (len + 2 > cap) {
                cap *= 2;
                char *grown = realloc(buf, cap);
                if (!grown) {
                    fprintf(stderr, "error: out of memory\n");
                    upi_fail(1);
                }
                buf = grown;
            }
            buf[len++] = (char)c;
        }
        if (!saw) { free(buf); break; }
        lineno++;
        if (len > 0 && buf[len - 1] == '\r') len--;
        buf[len] = 0;
        const char *s = buf;
        int indent = 0;
        while (*s == ' ' || *s == '\t') {
            indent += (*s == '\t') ? 4 : 1;
            s++;
        }
        if (!strncmp(s, "use", 3) &&
            (s[3] == ' ' || s[3] == '\t')) {
            if (indent != 0) {
                fprintf(stderr,
                        "error line %d: use must be at the top level, "
                        "like use \"greet\"\n", lineno);
                upi_fail(1);
            }
            const char *p = s + 3;
            while (*p == ' ' || *p == '\t') p++;
            if (*p != '"') {
                fprintf(stderr,
                        "error line %d: use needs a quoted name, "
                        "like use \"greet\"\n", lineno);
                upi_fail(1);
            }
            p++;
            char name[512];
            size_t n = 0;
            while (*p && *p != '"' && n + 1 < sizeof(name)) name[n++] = *p++;
            name[n] = 0;
            if (*p != '"') {
                fprintf(stderr, "error line %d: use name is not closed\n",
                        lineno);
                upi_fail(1);
            }
            p++;
            while (*p == ' ' || *p == '\t') p++;
            if (*p && *p != '#') {
                fprintf(stderr,
                        "error line %d: nothing may follow use \"%s\"\n",
                        lineno, name);
                upi_fail(1);
            }
            char resolved[1024];
            if (!resolve_use(name, from_dir, resolved, sizeof(resolved))) {
                fprintf(stderr,
                        "error line %d: cannot find package '%s' "
                        "(looked in upi_modules/%s, ./%s.upi, "
                        "stdlib/%s.upi); install it with: "
                        "upi install %s\n",
                        lineno, name, name, name, name, name);
                upi_fail(1);
            }
            load_program_file(resolved, depth + 1);
            free(buf);
            continue;
        }
        grow_lines();
        Line *ln = &lines[nlines];
        ln->text = buf;
        ln->lineno = lineno;
        ln->indent = indent;
        ln->blank = (*s == 0 || *s == '#');
        ln->file_idx = source_file_idx(path);
        nlines++;
    }
}


/* ---- embedding API (public declarations in include/upi.h) ----
 * One run at a time: the interpreter keeps its state in globals, so
 * upi_run_* is not thread-safe and must not be called re-entrantly.
 * State is reset before every run, so a host may run many programs
 * one after another in the same process. Program output (`show`)
 * goes to stdout and errors to stderr, like the standalone binary;
 * the return value is the program's exit status (0, the `exit with N`
 * code, or 1 on error). */
static void upi_reset_state(void) {
    for (int i = 0; i < nvars; i++) {
        free_value(vars[i]->value);
        free(vars[i]);
    }
    nvars = 0;
    for (int i = 0; i < n_global_names; i++) free(global_names[i]);
    n_global_names = 0;
    for (int i = 0; i < nfuncs; i++) free(funcs[i]);
    nfuncs = 0;
    for (int i = 0; i < nlines; i++) free(lines[i].text);
    nlines = 0;
    for (int i = 0; i < n_source_files; i++) free(source_files[i]);
    n_source_files = 0;
    cur_line = 0;
    cur_file = NULL;
    cur_scope = 0;
    next_scope = 1;
    loop_break = 0; loop_continue = 0; parse_loop_depth = 0;
    call_stack_depth = 0;
    while (try_top) { TryHandler *h = try_top; try_top = h->next; free(h); }
    compile_scope_counter = 0;
    compile_loop_depth = 0;
    prog_args = NULL;
    n_prog_args = 0;
    call_depth = 0;
    returning = 0;
    return_value = make_num(0);
    for (int i = 0; i < nslots; i++) {
        free(slots[i].name);
        free_value(slots[i].value);
    }
    nslots = 0;
    ndefined = 0;
    if (slot_hash) memset(slot_hash, 0, sizeof(int) * (size_t)slot_hash_cap);
    nfunc_defs = 0;
    for (int i = 0; i < nall_chunks; i++) {
        Chunk *c = all_chunks[i];
        for (int j = 0; j < c->nconsts; j++) free_value(c->consts[j]);
        free(c->consts);
        free(c->code);
        free(c->write_slots);
        free(c->write_module);
        free(c);
    }
    nall_chunks = 0;
    for (int i = 0; i < vm_sp; i++) free_value(vm_stack[i]);
    vm_sp = 0;
    n_included_files = 0;
    n_project_deps = 0;
}

const char *upi_version(void) { return UPI_VERSION; }

/* ---- optional gradual types (v0.7) ----
 * Unannotated names are "any" (empty type string) and stay fully
 * dynamic. Annotated bindings, parameters, arguments, and returns
 * are checked statically after parse, including during `upi check`. */
static struct {
    char name[MAX_NAME + 1];
    char type[MAX_TYPE + 1];
    int scope;
} *tenv = NULL;
static int ntenv = 0, cap_tenv = 0;
static int tscope = 0;
static char current_ret_type[MAX_TYPE + 1];
static int type_saw_give = 0;

static int type_is_any(const char *t) { return !t || !t[0] || !strcmp(t, "any"); }
static void type_set(char *dst, const char *src) {
    if (!src) src = "";
    snprintf(dst, MAX_TYPE + 1, "%s", src);
}
static void tenv_push_scope(void) { tscope++; }
static void tenv_pop_scope(void) {
    while (ntenv > 0 && tenv[ntenv - 1].scope == tscope) ntenv--;
    if (tscope > 0) tscope--;
}
static void tenv_bind(const char *name, const char *type) {
    for (int i = ntenv - 1; i >= 0; i--) {
        if (tenv[i].scope == tscope && !strcmp(tenv[i].name, name)) {
            type_set(tenv[i].type, type);
            return;
        }
    }
    if (ntenv == cap_tenv) {
        int cap = cap_tenv ? cap_tenv * 2 : 64;
        void *grown = realloc(tenv, sizeof(*tenv) * (size_t)cap);
        if (!grown) die("out of memory");
        tenv = grown;
        cap_tenv = cap;
    }
    snprintf(tenv[ntenv].name, MAX_NAME + 1, "%s", name);
    type_set(tenv[ntenv].type, type);
    tenv[ntenv].scope = tscope;
    ntenv++;
}
static const char *tenv_lookup(const char *name) {
    for (int i = ntenv - 1; i >= 0; i--)
        if (!strcmp(tenv[i].name, name) &&
            (tenv[i].scope == tscope || tenv[i].scope == 0))
            return tenv[i].type;
    return "";
}
static int type_starts(const char *t, const char *prefix) {
    return t && !strncmp(t, prefix, strlen(prefix));
}
static const char *list_elem_type(const char *t) {
    if (type_starts(t, "list of ")) return t + 8;
    return "";
}
static int types_compatible(const char *expected, const char *actual);
static int record_fields_compatible(const char *expected, const char *actual) {
    /* Walk "record with a as T and b as U" and compare overlapping fields. */
    const char *p = expected + strlen("record with ");
    while (*p) {
        char field[MAX_NAME + 1];
        char ftype[MAX_TYPE + 1];
        int n = 0;
        while (*p == ' ') p++;
        while (*p && *p != ' ' && n < MAX_NAME) field[n++] = *p++;
        field[n] = 0;
        while (*p == ' ') p++;
        if (!strncmp(p, "as ", 3)) p += 3;
        n = 0;
        int depth_and = 0;
        while (*p && n < MAX_TYPE) {
            if (!strncmp(p, " and ", 5) && depth_and == 0) break;
            if (!strncmp(p, "record with ", 12) || !strncmp(p, "list of ", 8))
                depth_and++;
            ftype[n++] = *p++;
        }
        ftype[n] = 0;
        while (n > 0 && ftype[n - 1] == ' ') ftype[--n] = 0;
        if (type_starts(actual, "record with ")) {
            const char *q = actual + strlen("record with ");
            int found = 0;
            while (*q) {
                char af[MAX_NAME + 1];
                char at[MAX_TYPE + 1];
                int m = 0;
                while (*q == ' ') q++;
                while (*q && *q != ' ' && m < MAX_NAME) af[m++] = *q++;
                af[m] = 0;
                while (*q == ' ') q++;
                if (!strncmp(q, "as ", 3)) q += 3;
                m = 0;
                while (*q && m < MAX_TYPE) {
                    if (!strncmp(q, " and ", 5)) break;
                    at[m++] = *q++;
                }
                at[m] = 0;
                if (!strcmp(af, field)) {
                    found = 1;
                    if (!types_compatible(ftype, at)) return 0;
                    break;
                }
                if (!strncmp(q, " and ", 5)) q += 5;
            }
            (void)found;
        }
        if (!strncmp(p, " and ", 5)) p += 5;
        else break;
    }
    return 1;
}
static int types_compatible(const char *expected, const char *actual) {
    if (type_is_any(expected) || type_is_any(actual)) return 1;
    if (!strcmp(expected, actual)) return 1;
    if (!strcmp(expected, "list") && type_starts(actual, "list")) return 1;
    if (type_starts(expected, "list of ") && !strcmp(actual, "list")) return 1;
    if (type_starts(expected, "list of ") && type_starts(actual, "list of "))
        return types_compatible(list_elem_type(expected), list_elem_type(actual));
    if (!strcmp(expected, "record") && type_starts(actual, "record")) return 1;
    if (type_starts(expected, "record with ") && !strcmp(actual, "record")) return 1;
    if (type_starts(expected, "record with ") && type_starts(actual, "record with "))
        return record_fields_compatible(expected, actual);
    return 0;
}
static void type_mismatch(const char *where, const char *expected, const char *actual) {
    char buf[512];
    snprintf(buf, sizeof(buf), "type mismatch: %s expects %s, got %s",
             where, expected, type_is_any(actual) ? "any" : actual);
    die(buf);
}
static void infer_expr(Expr *e, char *out);
static void infer_builtin(Expr *e, char *out) {
    const char *n = e->text;
    if (!strcmp(n, "length") || !strcmp(n, "numberof") || !strcmp(n, "fileexists") ||
        !strcmp(n, "year") || !strcmp(n, "month") || !strcmp(n, "day") ||
        !strcmp(n, "hour") || !strcmp(n, "minute") || !strcmp(n, "second") ||
        !strcmp(n, "weekday") || !strcmp(n, "timestamp") || !strcmp(n, "between") ||
        !strcmp(n, "contains") || !strcmp(n, "matches") || !strcmp(n, "byte") ||
        !strcmp(n, "gpuavailable") || !strcmp(n, "gpudot") ||
        !strcmp(n, "gpusum")) {
        strcpy(out, "number");
        return;
    }
    if (!strcmp(n, "uppercase") || !strcmp(n, "lowercase") || !strcmp(n, "trim") ||
        !strcmp(n, "join") || !strcmp(n, "replace") || !strcmp(n, "replacematching") ||
        !strcmp(n, "json") || !strcmp(n, "read") || !strcmp(n, "textof") ||
        !strcmp(n, "substring") || !strcmp(n, "datetext") || !strcmp(n, "timetext") ||
        !strcmp(n, "monthname")) {
        strcpy(out, "text");
        return;
    }
    if (!strcmp(n, "split") || !strcmp(n, "readlines") || !strcmp(n, "findall") ||
        !strcmp(n, "fields") || !strcmp(n, "arguments") ||
        !strcmp(n, "gpuadd") || !strcmp(n, "gpumultiply") ||
        !strcmp(n, "gpurelu") || !strcmp(n, "gpumatmul")) {
        strcpy(out, "list");
        return;
    }
    if (!strcmp(n, "now") || !strcmp(n, "today") || !strcmp(n, "date") ||
        !strcmp(n, "moment") || !strcmp(n, "momenttimestamp")) {
        strcpy(out, "date");
        return;
    }
    if (!strcmp(n, "httpget") || !strcmp(n, "httppost") || !strcmp(n, "httppostjson") ||
        !strcmp(n, "extract") || !strcmp(n, "finish") || !strcmp(n, "starthttpget") ||
        !strcmp(n, "gpuinfo")) {
        strcpy(out, "record");
        return;
    }
    if (!strcmp(n, "httpgetall")) {
        strcpy(out, "list");
        return;
    }
    if (!strcmp(n, "first") || !strcmp(n, "last") || !strcmp(n, "item") ||
        !strcmp(n, "field") || !strcmp(n, "find") || !strcmp(n, "parsejson")) {
        if (!strcmp(n, "item") && e->nchildren >= 2) {
            char src[MAX_TYPE + 1];
            infer_expr(e->children[1], src);
            if (type_starts(src, "list of ")) {
                type_set(out, list_elem_type(src));
                return;
            }
        }
        out[0] = 0;
        return;
    }
    out[0] = 0;
}
static void infer_expr(Expr *e, char *out) {
    out[0] = 0;
    if (!e) return;
    switch (e->kind) {
    case E_NUM: strcpy(out, "number"); break;
    case E_STR: strcpy(out, "text"); break;
    case E_NULL: strcpy(out, "nothing"); break;
    case E_VAR: type_set(out, tenv_lookup(e->text)); break;
    case E_LIST: {
        if (e->nchildren == 0) { strcpy(out, "list"); break; }
        char first[MAX_TYPE + 1];
        infer_expr(e->children[0], first);
        int same = !type_is_any(first);
        for (int i = 1; i < e->nchildren && same; i++) {
            char t[MAX_TYPE + 1];
            infer_expr(e->children[i], t);
            if (strcmp(t, first)) same = 0;
        }
        if (same) {
            strcpy(out, "list of ");
            type_append(out, first);
        } else strcpy(out, "list");
        break;
    }
    case E_RECORD: {
        if (e->nchildren == 0) { strcpy(out, "record"); break; }
        strcpy(out, "record with");
        for (int i = 0; i + 1 < e->nchildren; i += 2) {
            char ft[MAX_TYPE + 1];
            infer_expr(e->children[i + 1], ft);
            if (type_is_any(ft)) { strcpy(out, "record"); return; }
            type_append(out, i ? " and " : " ");
            type_append(out, e->children[i]->text);
            type_append(out, " as ");
            type_append(out, ft);
        }
        break;
    }
    case E_CALL: {
        Func *f = find_func(e->text);
        if (f) {
            int fixed = f->variadic ? f->arity - 1 : f->arity;
            for (int i = 0; i < e->nchildren; i++) {
                char at[MAX_TYPE + 1];
                infer_expr(e->children[i], at);
                const char *pt = "";
                if (f->variadic && i >= fixed) {
                    /* Extra args are collected into the variadic list.
                     * `many xs as list of T` means each extra arg is T. */
                    pt = list_elem_type(f->param_types[fixed]);
                    if (!pt[0]) pt = f->param_types[fixed];
                } else if (i < f->arity) pt = f->param_types[i];
                if (!type_is_any(pt) && !types_compatible(pt, at)) {
                    char where[128];
                    snprintf(where, sizeof(where), "argument %d of '%s'", i + 1, f->name);
                    if (e->col > 0) cur_col = e->col;
                    type_mismatch(where, pt, at);
                }
            }
            type_set(out, f->ret_type);
        }
        break;
    }
    case E_BUILTIN: infer_builtin(e, out); break;
    case E_UNARY:
        strcpy(out, "number");
        break;
    case E_BINARY: {
        if (!strcmp(e->text, "+")) {
            char l[MAX_TYPE + 1], r[MAX_TYPE + 1];
            infer_expr(e->left, l);
            infer_expr(e->right, r);
            if (!strcmp(l, "text") || !strcmp(r, "text")) strcpy(out, "text");
            else if (!strcmp(l, "list") || type_starts(l, "list of "))
                type_set(out, !strcmp(l, r) ? l : "list");
            else if (!strcmp(l, "record") || type_starts(l, "record"))
                strcpy(out, "record");
            else if (!strcmp(l, "date") || !strcmp(r, "date")) strcpy(out, "date");
            else if (!strcmp(l, "number") && !strcmp(r, "number")) strcpy(out, "number");
            else out[0] = 0;
        } else if (!strcmp(e->text, "-") && e->left) {
            char l[MAX_TYPE + 1], r[MAX_TYPE + 1];
            infer_expr(e->left, l);
            infer_expr(e->right, r);
            if (!strcmp(l, "date") && !strcmp(r, "date")) strcpy(out, "number");
            else if (!strcmp(l, "date")) strcpy(out, "date");
            else strcpy(out, "number");
        } else {
            strcpy(out, "number");
        }
        break;
    }
    }
}
static void typecheck_stmts(Stmt **stmts, int nstmts);
static void typecheck_stmt(Stmt *s) {
    cur_line = s->lineno;
    cur_col = s->col > 0 ? s->col : 1;
    cur_file = source_files[s->file_idx];
    char got[MAX_TYPE + 1];
    switch (s->kind) {
    case S_LET:
    case S_GLOBAL:
        infer_expr(s->expr, got);
        if (!type_is_any(s->type_ann) && !types_compatible(s->type_ann, got))
            type_mismatch(s->name, s->type_ann, got);
        tenv_bind(s->name, !type_is_any(s->type_ann) ? s->type_ann : got);
        break;
    case S_ASK:
        tenv_bind(s->name, s->type_ann[0] ? s->type_ann : "");
        break;
    case S_SHOW:
        for (int i = 0; i < s->nexprs; i++) infer_expr(s->exprs[i], got);
        break;
    case S_GIVE:
        infer_expr(s->expr, got);
        type_saw_give = 1;
        if (!type_is_any(current_ret_type) && !types_compatible(current_ret_type, got))
            type_mismatch("give", current_ret_type, got);
        break;
    case S_FUNC: {
        Func *f = find_func(s->name);
        if (f) {
            strcpy(f->ret_type, s->ret_type);
            for (int k = 0; k < s->arity; k++)
                strcpy(f->param_types[k], s->param_types[k]);
        }
        char saved_ret[MAX_TYPE + 1];
        int saved_give = type_saw_give;
        strcpy(saved_ret, current_ret_type);
        strcpy(current_ret_type, s->ret_type);
        type_saw_give = 0;
        tenv_push_scope();
        for (int k = 0; k < s->arity; k++)
            tenv_bind(s->params[k], s->param_types[k]);
        typecheck_stmts(s->body, s->nbody);
        if (!type_is_any(s->ret_type) && !type_saw_give &&
            strcmp(s->ret_type, "number"))
            type_mismatch(s->name, s->ret_type, "number");
        tenv_pop_scope();
        strcpy(current_ret_type, saved_ret);
        type_saw_give = saved_give;
        break;
    }
    case S_WHEN:
        infer_expr(s->expr, got);
        typecheck_stmts(s->body, s->nbody);
        typecheck_stmts(s->else_body, s->nelse);
        break;
    case S_WHILE:
    case S_REPEAT:
        infer_expr(s->expr, got);
        typecheck_stmts(s->body, s->nbody);
        break;
    case S_FOR: {
        infer_expr(s->expr, got);
        const char *elem = "";
        if (type_starts(got, "list of ")) elem = list_elem_type(got);
        else if (!strcmp(got, "record") || type_starts(got, "record")) elem = "text";
        tenv_bind(s->name, elem);
        typecheck_stmts(s->body, s->nbody);
        break;
    }
    case S_TRY:
        typecheck_stmts(s->body, s->nbody);
        if (s->name[0]) tenv_bind(s->name, "text");
        typecheck_stmts(s->else_body, s->nelse);
        break;
    case S_EXPR:
        infer_expr(s->expr, got);
        break;
    case S_ADD:
    case S_SET:
    case S_SET_FIELD:
    case S_REMOVE:
    case S_REMOVE_FIELD:
    case S_WRITE:
    case S_EXIT:
    case S_WAIT:
    case S_SERVE:
        if (s->expr) infer_expr(s->expr, got);
        if (s->expr2) infer_expr(s->expr2, got);
        break;
    default:
        break;
    }
}
static void typecheck_stmts(Stmt **stmts, int nstmts) {
    for (int i = 0; i < nstmts; i++) typecheck_stmt(stmts[i]);
}
static void typecheck_program(Stmt **program, int nprogram) {
    ntenv = 0;
    tscope = 0;
    current_ret_type[0] = 0;
    type_saw_give = 0;
    typecheck_stmts(program, nprogram);
}

static int upi_run_loaded(int check_only) {
    upi_check_mode = check_only;
    prescan_functions();
    Stmt **program = NULL;
    int nprogram = 0;
    int pos = 0;
    parse_block(&pos, nlines, -1, &program, &nprogram);
    typecheck_program(program, nprogram);
    Chunk *chunk = compile_program(program, nprogram);
    free_stmts(program, nprogram);
    if (!check_only) {
        Value result = vm_run(chunk);
        free_value(result);
    }
    return 0;
}

int upi_run_source(const char *source, int argc, char **argv) {
    if (!source) return 1;
    upi_reset_state();
    prog_args = argv;
    n_prog_args = argc > 0 ? argc : 0;
    upi_embed_status = 0;
    upi_embed_active = 1;
    if (setjmp(upi_embed_jump)) {
        upi_embed_active = 0;
        return upi_embed_status;
    }
    FILE *in = fmemopen((void *)source, strlen(source), "r");
    if (!in) { upi_embed_active = 0; return 1; }
    load_program_stream(in, "<embedded>", 0);
    fclose(in);
    int status = upi_run_loaded(0);
    upi_embed_active = 0;
    fflush(stdout);
    return status;
}

int upi_run_file(const char *path, int argc, char **argv) {
    if (!path) return 1;
    upi_reset_state();
    prog_args = argv;
    n_prog_args = argc > 0 ? argc : 0;
    upi_embed_status = 0;
    upi_embed_active = 1;
    if (setjmp(upi_embed_jump)) {
        upi_embed_active = 0;
        return upi_embed_status;
    }
    load_program_file(path, 0);
    int status = upi_run_loaded(0);
    upi_embed_active = 0;
    fflush(stdout);
    return status;
}

/* Parse and compile without running: no statement executes, so no
 * file, http, website, or exit side effect can happen. Returns 0
 * when the program (with its use "..." files) is well-formed. */
int upi_check_source(const char *source) {
    if (!source) return 1;
    upi_reset_state();
    upi_embed_status = 0;
    upi_embed_active = 1;
    if (setjmp(upi_embed_jump)) {
        upi_embed_active = 0;
        return upi_embed_status;
    }
    FILE *in = fmemopen((void *)source, strlen(source), "r");
    if (!in) { upi_embed_active = 0; return 1; }
    load_program_stream(in, "<embedded>", 0);
    fclose(in);
    int status = upi_run_loaded(1);
    upi_embed_active = 0;
    return status;
}

#ifndef UPI_NO_MAIN
#include "upi_rt_embed.h"
#include "upi_emit.inc"
/* ---- upi check / upi fmt ----
 * check: load (with use "..."), parse, and compile, but never run a
 * statement, so checking cannot write files, call http, serve a
 * website, or exit with the program's code. Style warnings (tab
 * indentation, trailing spaces, indent not a multiple of 4) print
 * to stderr and do not fail the check; a syntax/compile error does.
 * fmt: a safe, semantics-preserving formatter. It expands leading
 * tabs to 4 spaces, removes trailing spaces, collapses runs of
 * spaces outside text literals and comments to one, removes a space
 * before , : and ), collapses 2+ blank lines to one, and ends the
 * file with one newline. It never reindents a block, never touches
 * text inside "..." or after #, and formatting formatted output is
 * a no-op (idempotent), which the tests verify on every example. */
#define MAX_FMT_FILE 33554432
static char *read_whole_file(const char *path, size_t *out_len) {
    FILE *in = fopen(path, "rb");
    if (!in) return NULL;
    size_t cap = 65536, len = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(in); return NULL; }
    for (;;) {
        if (len + 8192 + 1 > cap) {
            cap *= 2;
            char *next = realloc(buf, cap);
            if (!next) { free(buf); fclose(in); return NULL; }
            buf = next;
        }
        size_t n = fread(buf + len, 1, 8192, in);
        len += n;
        if (len > MAX_FMT_FILE) { free(buf); fclose(in); return NULL; }
        if (n < 8192) break;
    }
    fclose(in);
    if (memchr(buf, 0, len)) { free(buf); return NULL; }
    buf[len] = 0;
    if (out_len) *out_len = len;
    return buf;
}
static void fmt_putc(char **out, size_t *len, size_t *cap, char c) {
    if (*len + 2 > *cap) {
        *cap = *cap ? *cap * 2 : 65536;
        *out = realloc(*out, *cap);
        if (!*out) { fprintf(stderr, "error: out of memory\n"); exit(1); }
    }
    (*out)[(*len)++] = c;
    (*out)[*len] = 0;
}
static char *format_source(const char *src) {
    char *out = NULL;
    size_t olen = 0, ocap = 0;
    int blank_run = 0;
    const char *p = src;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        while (line_len > 0 && (p[line_len - 1] == '\r' ||
                                p[line_len - 1] == ' ' ||
                                p[line_len - 1] == '\t'))
            line_len--;
        /* leading indent: tabs become 4 spaces, count preserved */
        size_t i = 0;
        int indent = 0;
        while (i < line_len && (p[i] == ' ' || p[i] == '\t')) {
            indent += (p[i] == '\t') ? 4 : 1;
            i++;
        }
        if (i >= line_len) { /* blank line */
            blank_run++;
            if (blank_run <= 1 && olen > 0)
                fmt_putc(&out, &olen, &ocap, '\n');
            p = eol ? eol + 1 : p + line_len;
            continue;
        }
        blank_run = 0;
        for (int k = 0; k < indent; k++)
            fmt_putc(&out, &olen, &ocap, ' ');
        int in_text = 0, pending_space = 0;
        for (; i < line_len; i++) {
            char c = p[i];
            if (in_text) {
                fmt_putc(&out, &olen, &ocap, c);
                if (c == '\\' && i + 1 < line_len)
                    fmt_putc(&out, &olen, &ocap, p[++i]);
                else if (c == '"')
                    in_text = 0;
                continue;
            }
            if (c == '#') { /* comment: copy the rest verbatim */
                if (pending_space && olen > 0 && out[olen - 1] != ' ')
                    fmt_putc(&out, &olen, &ocap, ' ');
                for (; i < line_len; i++)
                    fmt_putc(&out, &olen, &ocap, p[i]);
                break;
            }
            if (c == ' ' || c == '\t') { pending_space = 1; continue; }
            if (pending_space && olen > 0 && out[olen - 1] != ' ' &&
                out[olen - 1] != '\n' && c != ',' && c != ':' &&
                c != ')')
                fmt_putc(&out, &olen, &ocap, ' ');
            pending_space = 0;
            fmt_putc(&out, &olen, &ocap, c);
            if (c == '"') in_text = 1;
            if (c == ',' && i + 1 < line_len && p[i + 1] != ' ' &&
                p[i + 1] != '\t')
                fmt_putc(&out, &olen, &ocap, ' ');
        }
        fmt_putc(&out, &olen, &ocap, '\n');
        p = eol ? eol + 1 : p + line_len;
    }
    if (!out) {
        out = malloc(1);
        if (out) out[0] = 0;
    }
    return out;
}
static void style_warnings(const char *path, const char *src) {
    int lineno = 0;
    const char *p = src;
    while (*p) {
        lineno++;
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        size_t i = 0;
        int indent = 0, has_tab = 0;
        while (i < len && (p[i] == ' ' || p[i] == '\t')) {
            if (p[i] == '\t') has_tab = 1;
            indent += (p[i] == '\t') ? 4 : 1;
            i++;
        }
        if (has_tab)
            fprintf(stderr, "warning %s:%d: tab indentation "
                    "(upi fmt expands it to 4 spaces)\n", path, lineno);
        if (i < len && indent % 4 != 0)
            fprintf(stderr, "warning %s:%d: indent of %d is not a "
                    "multiple of 4\n", path, lineno, indent);
        if (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t'))
            fprintf(stderr, "warning %s:%d: trailing spaces\n",
                    path, lineno);
        p = eol ? eol + 1 : p + len;
    }
}
/* Returns an exit code, or -1 when argv is not check/fmt. */
static int check_fmt_command(int argc, char **argv) {
    if (argc < 2) return -1;
    if (!strcmp(argv[1], "check")) {
        if (argc < 3) {
            fprintf(stderr, "error: usage: upi check <file.upi>...\n");
            return 1;
        }
        int status = 0;
        for (int i = 2; i < argc; i++) {
            char *src = read_whole_file(argv[i], NULL);
            if (!src) {
                fprintf(stderr, "error: cannot open '%s'\n", argv[i]);
                status = 1;
                continue;
            }
            style_warnings(argv[i], src);
            free(src);
            /* Fresh state per file, like separate runs. Errors die()
             * with the usual line-numbered message. */
            upi_reset_state();
            load_program_file(argv[i], 0);
            upi_run_loaded(1);
            printf("ok %s\n", argv[i]);
        }
        return status;
    }
    if (!strcmp(argv[1], "fmt")) {
        int write = 0, check = 0, first = 2;
        while (first < argc && (!strcmp(argv[first], "--write") ||
                                !strcmp(argv[first], "--check"))) {
            if (!strcmp(argv[first], "--write")) write = 1;
            else check = 1;
            first++;
        }
        if (first >= argc || (!write && !check && argc - first > 1)) {
            fprintf(stderr, "error: usage: upi fmt [--write|--check] "
                    "<file.upi>...\n");
            return 1;
        }
        int status = 0;
        for (int i = first; i < argc; i++) {
            size_t len = 0;
            char *src = read_whole_file(argv[i], &len);
            if (!src) {
                fprintf(stderr, "error: cannot open '%s'\n", argv[i]);
                status = 1;
                continue;
            }
            char *formatted = format_source(src);
            if (check) {
                if (strcmp(src, formatted)) {
                    printf("needs formatting: %s\n", argv[i]);
                    status = 1;
                } else {
                    printf("ok %s\n", argv[i]);
                }
            } else if (write) {
                if (strcmp(src, formatted)) {
                    FILE *out_file = fopen(argv[i], "wb");
                    if (!out_file ||
                        fwrite(formatted, 1, strlen(formatted),
                               out_file) != strlen(formatted) ||
                        fclose(out_file) != 0) {
                        fprintf(stderr, "error: cannot write '%s'\n",
                                argv[i]);
                        status = 1;
                    } else {
                        printf("formatted %s\n", argv[i]);
                    }
                } else {
                    printf("ok %s\n", argv[i]);
                }
            } else {
                fputs(formatted, stdout);
            }
            free(src);
            free(formatted);
        }
        return status;
    }
    return -1;
}

int main(int argc, char **argv) {
    /* Free interpreter heap at process exit so ASan leak checks stay
     * useful. Errors and `exit` still go through exit(), which runs this. */
    atexit(upi_reset_state);
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        printf("Upi %s (%s)\n"
               "usage: upi [--tree] [file.upi] [arguments...]\n"
               "       upi init [name]\n"
               "       upi install [package-path-or-git-url]\n"
               "       upi packages\n"
               "       upi remove <name>\n"
               "       upi check <file.upi>... (parse+compile+types, never runs)\n"
               "       upi fmt [--write|--check] <file.upi>...\n"
               "       upi build <file.upi> [-o <output>]\n"
               "  default: compile the AST to bytecode and run the VM\n"
               "  --tree:  run the old tree-walking executor\n"
               "  arguments after the file are the program's "
               "`arguments` list\n", UPI_VERSION,
#ifdef UPI_WITH_TLS
               "https"
#else
               "http only, built without TLS"
#endif
               );
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "--version")) {
        printf("Upi %s (%s)\n", UPI_VERSION,
#ifdef UPI_WITH_TLS
               "https"
#else
               "http only, built without TLS"
#endif
               );
        return 0;
    }
    int check_fmt_result = check_fmt_command(argc, argv);
    if (check_fmt_result >= 0) return check_fmt_result;
    int build_result = build_command(argc, argv);
    if (build_result >= 0) return build_result;
    int package_result = package_command(argc, argv);
    if (package_result >= 0) return package_result;
    int tree_mode = 0;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!path && !strcmp(argv[i], "--tree")) tree_mode = 1;
        else if (!path) path = argv[i];
        else {
            prog_args = &argv[i];
            n_prog_args = argc - i;
            break;
        }
    }
    if (path) {
        load_program_file(path, 0);
    } else {
        load_program_stream(stdin, "<stdin>", 0);
    }
    /* Tokenizer -> parser -> AST for the whole program (with every
     * use "..." file spliced in), then either compile the AST to
     * bytecode and run the VM (default), or walk the AST with the
     * tree executor (--tree). */
    prescan_functions();
    Stmt **program = NULL;
    int nprogram = 0;
    int pos = 0;
    parse_block(&pos, nlines, -1, &program, &nprogram);
    typecheck_program(program, nprogram);
    if (tree_mode) {
        exec_stmts(program, nprogram);
        free_stmts(program, nprogram);
    } else {
        Chunk *chunk = compile_program(program, nprogram);
        free_stmts(program, nprogram);
        Value result = vm_run(chunk);
        free_value(result);
    }
    return 0;
}
#endif /* UPI_NO_MAIN */
