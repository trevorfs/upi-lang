/* Small regex engine shared by the native interpreter and the C that
 * the self-hosted compiler emits. Byte-oriented (same as Upi text
 * length). Dialect:
 *   literals, ., ^, $, *, +, ?, {n}, {n,}, {n,m}, |, (),
 *   [abc], [^abc], [a-z],
 *   escapes: \\ . ^ $ * + ? ( ) [ ] { } | / n t r d D w W s S
 * No backreferences, lookaheads, or Unicode classes.
 *
 * The including file must provide:
 *   static void die(const char *message);
 */
#ifndef UPI_REGEX_H
#define UPI_REGEX_H

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UPI_RX_MAX_CAP 9
#define UPI_RX_MAX_STEPS 1000000

typedef struct {
    const char *p;
    const char *pend;
    const char *s;
    const char *send;
    int steps;
    int ncaps;
    const char *cap_s[UPI_RX_MAX_CAP + 1];
    const char *cap_e[UPI_RX_MAX_CAP + 1];
} UpiRx;

typedef struct {
    int matched;
    const char *start;
    const char *end;
    int ncaps;
    const char *cap_s[UPI_RX_MAX_CAP + 1];
    const char *cap_e[UPI_RX_MAX_CAP + 1];
} UpiRxMatch;

static void upi_rx_fail(const char *what) {
    char buf[160];
    snprintf(buf, sizeof(buf), "invalid regex: %s", what);
    die(buf);
}

static int upi_rx_step(UpiRx *rx) {
    if (++rx->steps > UPI_RX_MAX_STEPS) die("regex took too long");
    return 1;
}

static int upi_rx_is_digit(unsigned char c) { return c >= '0' && c <= '9'; }
static int upi_rx_is_word(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') || c == '_';
}
static int upi_rx_is_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
           c == '\v';
}

static int upi_rx_class_has(const char *cls, const char *end, unsigned char c) {
    int neg = 0;
    const char *p = cls;
    if (p < end && *p == '^') { neg = 1; p++; }
    int found = 0;
    int first = 1;
    while (p < end) {
        unsigned char a;
        if (*p == '\\' && p + 1 < end) {
            p++;
            switch (*p) {
            case 'n': a = '\n'; break;
            case 't': a = '\t'; break;
            case 'r': a = '\r'; break;
            case 'd': if (upi_rx_is_digit(c)) found = 1; p++; first = 0; continue;
            case 'D': if (!upi_rx_is_digit(c)) found = 1; p++; first = 0; continue;
            case 'w': if (upi_rx_is_word(c)) found = 1; p++; first = 0; continue;
            case 'W': if (!upi_rx_is_word(c)) found = 1; p++; first = 0; continue;
            case 's': if (upi_rx_is_space(c)) found = 1; p++; first = 0; continue;
            case 'S': if (!upi_rx_is_space(c)) found = 1; p++; first = 0; continue;
            default: a = (unsigned char)*p; break;
            }
            p++;
        } else {
            a = (unsigned char)*p++;
        }
        if (!first && a == '-' && p < end) {
            unsigned char b;
            if (*p == '\\' && p + 1 < end) {
                p++;
                switch (*p) {
                case 'n': b = '\n'; break;
                case 't': b = '\t'; break;
                case 'r': b = '\r'; break;
                default: b = (unsigned char)*p; break;
                }
                p++;
            } else b = (unsigned char)*p++;
            if (c >= a && c <= b) found = 1;
        } else if (c == a) found = 1;
        first = 0;
    }
    return neg ? !found : found;
}

static const char *upi_rx_skip_class(const char *p, const char *end) {
    if (p >= end || *p != '[') upi_rx_fail("expected '['");
    p++;
    if (p < end && *p == '^') p++;
    if (p < end && *p == ']') p++; /* leading ] is a literal */
    while (p < end && *p != ']') {
        if (*p == '\\') {
            p++;
            if (p >= end) upi_rx_fail("unterminated escape in class");
        }
        p++;
    }
    if (p >= end || *p != ']') upi_rx_fail("unterminated character class");
    return p + 1;
}

static const char *upi_rx_skip_atom(const char *p, const char *end, int *ncaps);

static const char *upi_rx_skip_quant(const char *p, const char *end) {
    if (p >= end) return p;
    if (*p == '*' || *p == '+' || *p == '?') return p + 1;
    if (*p == '{') {
        const char *q = p + 1;
        if (q >= end || !upi_rx_is_digit((unsigned char)*q))
            upi_rx_fail("expected a number in {n,m}");
        while (q < end && upi_rx_is_digit((unsigned char)*q)) q++;
        if (q < end && *q == ',') {
            q++;
            while (q < end && upi_rx_is_digit((unsigned char)*q)) q++;
        }
        if (q >= end || *q != '}') upi_rx_fail("unterminated {n,m}");
        return q + 1;
    }
    return p;
}

static const char *upi_rx_skip_atom(const char *p, const char *end, int *ncaps) {
    if (p >= end) upi_rx_fail("unexpected end of pattern");
    if (*p == '(') {
        p++;
        if (ncaps) {
            if (*ncaps < UPI_RX_MAX_CAP) (*ncaps)++;
            else upi_rx_fail("too many capturing groups (max 9)");
        }
        while (p < end && *p != ')') {
            if (*p == '|') { p++; continue; }
            p = upi_rx_skip_atom(p, end, ncaps);
            p = upi_rx_skip_quant(p, end);
        }
        if (p >= end || *p != ')') upi_rx_fail("unterminated group");
        return p + 1;
    }
    if (*p == '[') return upi_rx_skip_class(p, end);
    if (*p == '\\') {
        if (p + 1 >= end) upi_rx_fail("unterminated escape");
        return p + 2;
    }
    if (*p == ')' || *p == '|' || *p == '*' || *p == '+' || *p == '?' ||
        *p == '{')
        upi_rx_fail("unexpected operator");
    return p + 1;
}

static void upi_rx_validate(const char *pat) {
    if (!pat[0]) upi_rx_fail("pattern cannot be empty");
    if (strlen(pat) > 2048) upi_rx_fail("pattern too long");
    const char *p = pat;
    const char *end = pat + strlen(pat);
    int ncaps = 0;
    int prev_atom = 0;
    while (p < end) {
        if (*p == '^' || *p == '$') { p++; prev_atom = 0; continue; }
        if (*p == '|') {
            if (!prev_atom) upi_rx_fail("empty alternative");
            p++;
            prev_atom = 0;
            if (p >= end || *p == '|' || *p == ')')
                upi_rx_fail("empty alternative");
            continue;
        }
        if (*p == ')') upi_rx_fail("unmatched ')'");
        p = upi_rx_skip_atom(p, end, &ncaps);
        /* ncaps counted only at validate time */
        const char *after = upi_rx_skip_quant(p, end);
        if (after != p) {
            /* reject stacked quantifiers like a** */
            const char *again = upi_rx_skip_quant(after, end);
            if (again != after) upi_rx_fail("stacked quantifiers");
        }
        p = after;
        prev_atom = 1;
    }
}

static int upi_rx_match_alt(UpiRx *rx, const char **pp, const char **sp);

static int upi_rx_match_escape(UpiRx *rx, char e, unsigned char c) {
    (void)rx;
    switch (e) {
    case 'n': return c == '\n';
    case 't': return c == '\t';
    case 'r': return c == '\r';
    case 'd': return upi_rx_is_digit(c);
    case 'D': return !upi_rx_is_digit(c);
    case 'w': return upi_rx_is_word(c);
    case 'W': return !upi_rx_is_word(c);
    case 's': return upi_rx_is_space(c);
    case 'S': return !upi_rx_is_space(c);
    default: return c == (unsigned char)e;
    }
}

static int upi_rx_match_atom(UpiRx *rx, const char **pp, const char **sp) {
    upi_rx_step(rx);
    const char *p = *pp;
    const char *s = *sp;
    if (p >= rx->pend) return 0;
    if (*p == '(') {
        int cap = 0;
        /* Count groups by scanning: assigned at match time via ncaps walk.
         * We store the group index in the pattern by counting '(' so far
         * from the start, skipping escaped ones. */
        int idx = 0;
        for (const char *q = rx->p; q < p; q++) {
            if (*q == '\\') { q++; continue; }
            if (*q == '[') {
                q = upi_rx_skip_class(q, rx->pend) - 1;
                continue;
            }
            if (*q == '(') idx++;
        }
        idx++;
        if (idx <= UPI_RX_MAX_CAP) cap = idx;
        const char *inner = p + 1;
        const char *save_s = cap ? rx->cap_s[cap] : NULL;
        const char *save_e = cap ? rx->cap_e[cap] : NULL;
        if (cap) { rx->cap_s[cap] = s; rx->cap_e[cap] = NULL; }
        const char *ip = inner;
        const char *is = s;
        if (!upi_rx_match_alt(rx, &ip, &is)) {
            if (cap) { rx->cap_s[cap] = save_s; rx->cap_e[cap] = save_e; }
            return 0;
        }
        if (ip >= rx->pend || *ip != ')') return 0;
        if (cap) rx->cap_e[cap] = is;
        *pp = ip + 1;
        *sp = is;
        return 1;
    }
    if (s >= rx->send && *p != '^' && *p != '$') return 0;
    if (*p == '.') {
        if (s >= rx->send || *s == '\n') return 0;
        *pp = p + 1;
        *sp = s + 1;
        return 1;
    }
    if (*p == '[') {
        const char *close = upi_rx_skip_class(p, rx->pend);
        if (s >= rx->send) return 0;
        if (!upi_rx_class_has(p + 1, close - 1, (unsigned char)*s)) return 0;
        *pp = close;
        *sp = s + 1;
        return 1;
    }
    if (*p == '\\') {
        if (s >= rx->send) return 0;
        if (!upi_rx_match_escape(rx, p[1], (unsigned char)*s)) return 0;
        *pp = p + 2;
        *sp = s + 1;
        return 1;
    }
    if (*p == '^' || *p == '$' || *p == ')' || *p == '|') return 0;
    if (s >= rx->send || *s != *p) return 0;
    *pp = p + 1;
    *sp = s + 1;
    return 1;
}

static int upi_rx_parse_braces(const char *p, const char *end, int *min, int *max,
                               const char **after) {
    /* p points at '{' */
    const char *q = p + 1;
    int n = 0;
    while (q < end && upi_rx_is_digit((unsigned char)*q)) {
        n = n * 10 + (*q - '0');
        if (n > 1000) upi_rx_fail("{n,m} is too large");
        q++;
    }
    *min = n;
    *max = n;
    if (q < end && *q == ',') {
        q++;
        if (q < end && *q == '}') *max = 1000;
        else {
            n = 0;
            if (q >= end || !upi_rx_is_digit((unsigned char)*q))
                upi_rx_fail("expected a number in {n,m}");
            while (q < end && upi_rx_is_digit((unsigned char)*q)) {
                n = n * 10 + (*q - '0');
                if (n > 1000) upi_rx_fail("{n,m} is too large");
                q++;
            }
            *max = n;
        }
    }
    *after = q + 1;
    if (*max < *min) upi_rx_fail("{n,m} has max smaller than min");
    return 1;
}

static int upi_rx_match_alt(UpiRx *rx, const char **pp, const char **sp);
static int upi_rx_match_concat(UpiRx *rx, const char **pp, const char **sp);

static int upi_rx_match_quant(UpiRx *rx, const char **pp, const char **sp) {
    const char *atom = *pp;
    int dummy = 0;
    const char *after_atom = upi_rx_skip_atom(atom, rx->pend, &dummy);
    const char *after_q = upi_rx_skip_quant(after_atom, rx->pend);
    int min = 1, max = 1;
    if (after_q != after_atom) {
        if (*after_atom == '*') { min = 0; max = 1000000; }
        else if (*after_atom == '+') { min = 1; max = 1000000; }
        else if (*after_atom == '?') { min = 0; max = 1; }
        else upi_rx_parse_braces(after_atom, rx->pend, &min, &max, &after_q);
    }
    /* Greedy: take as many as possible, then backtrack into the rest. */
    const char *positions[1024];
    const char *cap_s_at[1024][UPI_RX_MAX_CAP + 1];
    const char *cap_e_at[1024][UPI_RX_MAX_CAP + 1];
    int npos = 0;
    const char *s = *sp;
    positions[npos] = s;
    memcpy(cap_s_at[npos], rx->cap_s, sizeof(rx->cap_s));
    memcpy(cap_e_at[npos], rx->cap_e, sizeof(rx->cap_e));
    npos++;
    while (npos - 1 < max && npos < 1024) {
        const char *ap = atom;
        const char *as = s;
        if (!upi_rx_match_atom(rx, &ap, &as)) break;
        if (as == s) { /* zero-width: take once and stop */
            s = as;
            positions[npos] = s;
            memcpy(cap_s_at[npos], rx->cap_s, sizeof(rx->cap_s));
            memcpy(cap_e_at[npos], rx->cap_e, sizeof(rx->cap_e));
            npos++;
            break;
        }
        s = as;
        positions[npos] = s;
        memcpy(cap_s_at[npos], rx->cap_s, sizeof(rx->cap_s));
        memcpy(cap_e_at[npos], rx->cap_e, sizeof(rx->cap_e));
        npos++;
    }
    int taken = npos - 1;
    while (taken >= min) {
        memcpy(rx->cap_s, cap_s_at[taken], sizeof(rx->cap_s));
        memcpy(rx->cap_e, cap_e_at[taken], sizeof(rx->cap_e));
        const char *rp = after_q;
        const char *rs = positions[taken];
        if (upi_rx_match_concat(rx, &rp, &rs)) {
            *pp = rp;
            *sp = rs;
            return 1;
        }
        taken--;
    }
    return 0;
}

static int upi_rx_match_concat(UpiRx *rx, const char **pp, const char **sp) {
    const char *p = *pp;
    const char *s = *sp;
    upi_rx_step(rx);
    if (p >= rx->pend || *p == '|' || *p == ')') {
        *pp = p;
        *sp = s;
        return 1;
    }
    if (*p == '^') {
        if (s != rx->s) return 0;
        p++;
        *pp = p;
        *sp = s;
        return upi_rx_match_concat(rx, pp, sp);
    }
    if (*p == '$') {
        if (s != rx->send) return 0;
        p++;
        *pp = p;
        *sp = s;
        return upi_rx_match_concat(rx, pp, sp);
    }
    *pp = p;
    *sp = s;
    return upi_rx_match_quant(rx, pp, sp);
}

static int upi_rx_match_alt(UpiRx *rx, const char **pp, const char **sp) {
    const char *p = *pp;
    const char *start_s = *sp;
    for (;;) {
        const char *cp = p;
        const char *cs = start_s;
        const char *save_s[UPI_RX_MAX_CAP + 1];
        const char *save_e[UPI_RX_MAX_CAP + 1];
        memcpy(save_s, rx->cap_s, sizeof(save_s));
        memcpy(save_e, rx->cap_e, sizeof(save_e));
        if (upi_rx_match_concat(rx, &cp, &cs)) {
            *pp = cp;
            *sp = cs;
            return 1;
        }
        memcpy(rx->cap_s, save_s, sizeof(save_s));
        memcpy(rx->cap_e, save_e, sizeof(save_e));
        int depth = 0;
        int advanced = 0;
        while (p < rx->pend) {
            if (*p == '\\') { p += 2; continue; }
            if (*p == '[') { p = upi_rx_skip_class(p, rx->pend); continue; }
            if (*p == '(') { depth++; p++; continue; }
            if (*p == ')') {
                if (depth == 0) { *pp = p; return 0; }
                depth--; p++; continue;
            }
            if (*p == '|' && depth == 0) { p++; advanced = 1; break; }
            p++;
        }
        if (!advanced) {
            *pp = p;
            return 0;
        }
    }
}

static int upi_rx_search(const char *pat, const char *text, int whole,
                         UpiRxMatch *out) {
    upi_rx_validate(pat);
    memset(out, 0, sizeof(*out));
    UpiRx rx;
    memset(&rx, 0, sizeof(rx));
    rx.p = pat;
    rx.pend = pat + strlen(pat);
    rx.s = text;
    rx.send = text + strlen(text);
    const char *start = text;
    for (;;) {
        rx.steps = 0;
        memset(rx.cap_s, 0, sizeof(rx.cap_s));
        memset(rx.cap_e, 0, sizeof(rx.cap_e));
        const char *pp = rx.p;
        const char *sp = start;
        rx.cap_s[0] = start;
        if (upi_rx_match_alt(&rx, &pp, &sp) &&
            (pp >= rx.pend) &&
            (!whole || (start == text && sp == rx.send))) {
            out->matched = 1;
            out->start = start;
            out->end = sp;
            out->ncaps = 0;
            for (int i = 1; i <= UPI_RX_MAX_CAP; i++) {
                out->cap_s[i] = rx.cap_s[i];
                out->cap_e[i] = rx.cap_e[i];
                if (rx.cap_s[i]) out->ncaps = i;
            }
            out->cap_s[0] = start;
            out->cap_e[0] = sp;
            return 1;
        }
        if (whole || start >= rx.send) return 0;
        start++;
    }
}

static char *upi_rx_dup_range(const char *a, const char *b) __attribute__((unused));
static char *upi_rx_dup_range(const char *a, const char *b) {
    size_t n = (size_t)(b - a);
    char *s = malloc(n + 1);
    if (!s) die("out of memory");
    memcpy(s, a, n);
    s[n] = 0;
    return s;
}

/* Replace every non-overlapping match. $0..$9 insert groups, $$ is '$'.
 * Empty matches advance one byte so the scan always finishes. */
static char *upi_rx_replace(const char *pat, const char *repl, const char *text,
                            size_t max_out) {
    upi_rx_validate(pat);
    size_t tlen = strlen(text);
    size_t cap = 64;
    char *out = malloc(cap);
    if (!out) die("out of memory");
    size_t olen = 0;
    const char *cursor = text;
    int guard = 0;
    for (;;) {
        if (++guard > 100000) die("regex took too long");
        UpiRxMatch m;
        if (!upi_rx_search(pat, cursor, 0, &m)) {
            size_t rest = strlen(cursor);
            if (olen + rest > max_out) { free(out); die("string too long"); }
            while (olen + rest + 1 > cap) {
                cap *= 2;
                char *g = realloc(out, cap);
                if (!g) die("out of memory");
                out = g;
            }
            memcpy(out + olen, cursor, rest + 1);
            return out;
        }
        size_t prefix = (size_t)(m.start - cursor);
        /* append prefix */
        if (olen + prefix > max_out) { free(out); die("string too long"); }
        while (olen + prefix + 1 > cap) {
            cap *= 2;
            char *g = realloc(out, cap);
            if (!g) die("out of memory");
            out = g;
        }
        memcpy(out + olen, cursor, prefix);
        olen += prefix;
        /* expand replacement */
        for (const char *r = repl; *r; r++) {
            const char *ins = NULL;
            size_t n = 1;
            char one = *r;
            if (*r == '$' && r[1]) {
                if (r[1] == '$') { r++; one = '$'; }
                else if (r[1] >= '0' && r[1] <= '9') {
                    int g = r[1] - '0';
                    r++;
                    if (g == 0) { ins = m.start; n = (size_t)(m.end - m.start); }
                    else if (m.cap_s[g] && m.cap_e[g]) {
                        ins = m.cap_s[g];
                        n = (size_t)(m.cap_e[g] - m.cap_s[g]);
                    } else { ins = ""; n = 0; }
                }
            }
            if (!ins) { ins = &one; n = 1; }
            if (olen + n > max_out) { free(out); die("string too long"); }
            while (olen + n + 1 > cap) {
                cap *= 2;
                char *g = realloc(out, cap);
                if (!g) die("out of memory");
                out = g;
            }
            memcpy(out + olen, ins, n);
            olen += n;
        }
        if (m.end == m.start) {
            if (m.end >= text + tlen) {
                out[olen] = 0;
                return out;
            }
            if (olen + 1 > max_out) { free(out); die("string too long"); }
            while (olen + 2 > cap) {
                cap *= 2;
                char *g = realloc(out, cap);
                if (!g) die("out of memory");
                out = g;
            }
            out[olen++] = *m.end;
            cursor = m.end + 1;
        } else {
            cursor = m.end;
        }
        if (cursor > text + tlen) break;
    }
    out[olen] = 0;
    return out;
}

#endif
