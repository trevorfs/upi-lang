/* Runtime for programs produced by `upi build`. */
#ifndef UPI_RT_H
#define UPI_RT_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct UVal UVal;
typedef struct UList UList;
typedef struct URec URec;

enum { UV_NUM = 0, UV_STR, UV_LIST, UV_REC, UV_NULL, UV_TIME };

/* IEEE-754 NaN-boxed 8-byte value (down from 24 bytes: 3x smaller).
 * Heap pointers must fit in 48 bits. Supported targets: x86-64 and
 * ARM64 with <=48-bit virtual addresses, and 32-bit targets including
 * wasm32. Virtual-address width is a runtime property, so compile-time
 * checks only cover pointer width and the 48-bit mask. uv_box_ptr is
 * the enforcer: a pointer outside that range dies with
 * "pointer exceeds 48-bit NaN-boxing range" instead of truncating. */
struct UVal {
    uint64_t bits;
};

#define UV_QNAN     0xFFF8000000000000ULL
#define UV_TAG_MSK  0xFFFF000000000000ULL
#define UV_PTR_MSK  0x0000FFFFFFFFFFFFULL
#define UV_TAG_NULL (UV_QNAN | (0ULL << 48))
#define UV_TAG_STR  (UV_QNAN | (1ULL << 48))
#define UV_TAG_LIST (UV_QNAN | (2ULL << 48))
#define UV_TAG_REC  (UV_QNAN | (3ULL << 48))
#define UV_TAG_TIME (UV_QNAN | (4ULL << 48))

_Static_assert(sizeof(void *) == 8 || sizeof(void *) == 4,
               "NaN-boxing supports only 32- or 64-bit pointers");
_Static_assert(UV_PTR_MSK == 0x0000FFFFFFFFFFFFULL,
               "NaN-box pointer mask must be 48 bits");

static inline int uv_kind(UVal v) {
    if ((v.bits & UV_QNAN) != UV_QNAN) return UV_NUM;
    switch (v.bits & UV_TAG_MSK) {
    case UV_TAG_STR:  return UV_STR;
    case UV_TAG_LIST: return UV_LIST;
    case UV_TAG_REC:  return UV_REC;
    case UV_TAG_TIME: return UV_TIME;
    default:          return UV_NULL;
    }
}
static inline void *uv_ptr(UVal v) {
    return (void *)(uintptr_t)(v.bits & UV_PTR_MSK);
}
static inline double uv_raw_num(UVal v) {
    double d;
    memcpy(&d, &v.bits, sizeof(d));
    return d;
}

UVal uv_num(double n);
UVal uv_str(const char *s);
UVal uv_str_len(const char *s, size_t n);
UVal uv_null(void);
UVal uv_time(double seconds);
UVal uv_list(void);
UVal uv_rec(void);
UVal uv_clone(UVal v);
void uv_retain(UVal v);
void uv_release(UVal v);

int uv_truthy(UVal v);
int uv_equal(UVal a, UVal b);
UVal uv_add(UVal a, UVal b);
UVal uv_sub(UVal a, UVal b);
UVal uv_mul(UVal a, UVal b);
UVal uv_div(UVal a, UVal b);
UVal uv_mod(UVal a, UVal b);
UVal uv_neg(UVal a);
UVal uv_cmp(const char *op, UVal a, UVal b);
UVal uv_not(UVal a);

void uv_show_begin(void);
void uv_show_value(UVal v, int space);
void uv_show_end(void);

UVal uv_get(const char *name);
UVal *uv_get_mut(const char *name);
void uv_append_inplace(UVal *target, UVal rhs);
int uv_try_get(const char *name, UVal *out);
void uv_set(const char *name, UVal v);
void uv_push_scope(void);
void uv_pop_scope(void);
void uv_bind(const char *name, UVal v);
UVal uv_local_get(UVal *slot);
void uv_local_set(UVal *slot, UVal v);

void uv_unique(UVal *v);
void uv_list_push(UVal *list, UVal item);
UVal uv_length(UVal v);
UVal uv_for_snapshot(UVal v);
UVal uv_item(UVal idx, UVal seq);
UVal uv_first(UVal v);
UVal uv_last(UVal v);
UVal uv_field(UVal key, UVal rec);
UVal uv_fields(UVal rec);
void uv_set_item(UVal *list, UVal idx, UVal v);
void uv_set_field(UVal *rec, UVal key, UVal v);
void uv_remove_item(UVal *list, int flag, UVal idx);
void uv_remove_field(UVal *rec, UVal key);

UVal uv_upper(UVal v);
UVal uv_lower(UVal v);
UVal uv_trim(UVal v);
UVal uv_split(UVal text, UVal sep);
UVal uv_join(UVal list, UVal sep);
UVal uv_replace(UVal oldv, UVal newv, UVal text);
UVal uv_contains(UVal a, UVal b);
UVal uv_starts(UVal a, UVal b);
UVal uv_ends(UVal a, UVal b);
UVal uv_substring(UVal text, UVal from, UVal to);
UVal uv_number_of(UVal v);
UVal uv_text_of(UVal v);
UVal uv_json_of(UVal v);
UVal uv_parse_json(UVal v);
UVal uv_matches(UVal text, UVal pat);
UVal uv_find(UVal pat, UVal text);
UVal uv_findall(UVal pat, UVal text);
UVal uv_extract(UVal pat, UVal text);
UVal uv_replace_matching(UVal pat, UVal repl, UVal text);

UVal uv_read_file(UVal path);
UVal uv_read_lines(UVal path);
UVal uv_file_exists(UVal path);
void uv_write_file(UVal text, UVal path, int append);

UVal uv_now(void);
UVal uv_today(void);
UVal uv_date(UVal text);
UVal uv_moment(UVal text);
UVal uv_date_text(UVal v);
UVal uv_time_text(UVal v);
UVal uv_time_part(const char *part, UVal v);
UVal uv_month_name(UVal v);
UVal uv_timestamp(UVal v);
UVal uv_moment_at(UVal n);
UVal uv_between(const char *unit, UVal a, UVal b);

UVal uv_http_get(UVal url, UVal headers);
UVal uv_http_post(UVal url, UVal body, UVal headers);
UVal uv_http_post_json(UVal url, UVal body, UVal headers);
UVal uv_http_get_all(UVal urls);
UVal uv_start_http_get(UVal url);
UVal uv_finish(UVal task);
void uv_wait(UVal seconds);
UVal uv_arguments(void);

void uv_try_push(void);
int uv_try_caught(void);
UVal uv_try_message(void);
void uv_try_pop(void);
void *uv_try_buf(void);
void uv_die(const char *msg);
void uv_exit(int code);

void uv_rt_init(int argc, char **argv);
void uv_rt_shutdown(void);
void uv_serve(UVal port, UVal host, UVal (*handler)(UVal request));

double uv_as_num(UVal v);
UVal uv_from_num(double n);
double uv_checked(double result, double a, double b);

double uv_nn_add(double a, double b);
double uv_nn_sub(double a, double b);
double uv_nn_mul(double a, double b);
double uv_nn_div(double a, double b);
double uv_nn_mod(double a, double b);
double uv_nn_neg(double a);

double uv_length_num(UVal v);
double uv_list_get_num(UVal list, double idx);
void uv_list_set_num(UVal *list, double idx, double v);
void uv_list_push_num(UVal *list, double v);
double uv_byte(UVal idx, UVal text);

#endif
