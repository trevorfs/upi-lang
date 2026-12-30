/* C emitter for `upi build`. Included from native/upi.c so it can
 * walk the same AST the interpreter uses. */

static void emit_c_string(FILE *out, const char *s) {
    fputc('"', out);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') fprintf(out, "\\%c", c);
        else if (c == '\n') fputs("\\n", out);
        else if (c == '\t') fputs("\\t", out);
        else if (c < 32) fprintf(out, "\\%03o", c);
        else fputc(c, out);
    }
    fputc('"', out);
}

static int emit_tmp = 0;
static const char *emit_cname(const char *name) {
    static char buf[128];
    snprintf(buf, sizeof(buf), "upi_fn_%s", name);
    return buf;
}

#define EMIT_MAX_LOCALS 512
static char emit_locals[EMIT_MAX_LOCALS][MAX_NAME + 1];
static char emit_ltype[EMIT_MAX_LOCALS][MAX_TYPE + 1];
static int emit_nlocals = 0;
static int emit_in_func = 0;
static int emit_num_abi = 0;
static Stmt *emit_cur_func = NULL;

static void emit_expr(FILE *out, Expr *e);
static void emit_stmts_c(FILE *out, Stmt **stmts, int n, int indent, int in_function);
static int emit_num_expr(FILE *out, Expr *e);
static void emit_num_stmts(FILE *out, Stmt **stmts, int n, int indent);

static int emit_has_num_abi(Func *f) {
    return f && !f->variadic && f->ret_type[0] && !strcmp(f->ret_type, "number");
}

static int emit_local_index(const char *name) {
    for (int i = 0; i < emit_nlocals; i++)
        if (!strcmp(emit_locals[i], name)) return i;
    return -1;
}
static int emit_local_is_num(const char *name) {
    int i = emit_local_index(name);
    return i >= 0 && !strcmp(emit_ltype[i], "number");
}
static int emit_local_is_list_num(const char *name) {
    int i = emit_local_index(name);
    return i >= 0 && !strcmp(emit_ltype[i], "list of number");
}
static void emit_add_local(const char *name, const char *type) {
    int i = emit_local_index(name);
    if (i >= 0) {
        if (type && type[0] && !emit_ltype[i][0])
            snprintf(emit_ltype[i], MAX_TYPE + 1, "%s", type);
        else if (type && type[0] && emit_ltype[i][0] && strcmp(emit_ltype[i], type))
            emit_ltype[i][0] = 0; /* mixed use: keep boxed */
        return;
    }
    if (emit_nlocals >= EMIT_MAX_LOCALS) return;
    snprintf(emit_locals[emit_nlocals], MAX_NAME + 1, "%s", name);
    snprintf(emit_ltype[emit_nlocals], MAX_TYPE + 1, "%s", type ? type : "");
    emit_nlocals++;
}

static void emit_infer(Expr *e, char *out);

static void emit_infer(Expr *e, char *out) {
    out[0] = 0;
    if (!e) return;
    switch (e->kind) {
    case E_NUM: strcpy(out, "number"); break;
    case E_STR: strcpy(out, "text"); break;
    case E_NULL: strcpy(out, "nothing"); break;
    case E_VAR: {
        int i = emit_local_index(e->text);
        if (i >= 0) snprintf(out, MAX_TYPE + 1, "%s", emit_ltype[i]);
        break;
    }
    case E_LIST: {
        if (e->nchildren == 0) { strcpy(out, "list"); break; }
        char first[MAX_TYPE + 1];
        emit_infer(e->children[0], first);
        int same = first[0] != 0;
        for (int i = 1; i < e->nchildren && same; i++) {
            char t[MAX_TYPE + 1];
            emit_infer(e->children[i], t);
            if (strcmp(t, first)) same = 0;
        }
        if (same) snprintf(out, MAX_TYPE + 1, "list of %.240s", first);
        else strcpy(out, "list");
        break;
    }
    case E_CALL: {
        Func *f = find_func(e->text);
        if (f && f->ret_type[0]) snprintf(out, MAX_TYPE + 1, "%s", f->ret_type);
        break;
    }
    case E_UNARY:
        strcpy(out, "number");
        break;
    case E_BINARY:
        if (!strcmp(e->text, "+")) {
            char l[MAX_TYPE + 1], r[MAX_TYPE + 1];
            emit_infer(e->left, l);
            emit_infer(e->right, r);
            if (!strcmp(l, "text") || !strcmp(r, "text")) strcpy(out, "text");
            else strcpy(out, "number");
        } else strcpy(out, "number");
        break;
    case E_BUILTIN: {
        const char *n = e->text;
        if (!strcmp(n, "length") || !strcmp(n, "numberof") || !strcmp(n, "byte") ||
            !strcmp(n, "fileexists") || !strcmp(n, "contains") || !strcmp(n, "matches"))
            strcpy(out, "number");
        else if (!strcmp(n, "item") && e->nchildren >= 2) {
            char src[MAX_TYPE + 1];
            emit_infer(e->children[1], src);
            if (!strcmp(src, "list of number")) strcpy(out, "number");
            else if (!strcmp(src, "text")) strcpy(out, "text");
        } else if (!strcmp(n, "uppercase") || !strcmp(n, "lowercase") ||
                   !strcmp(n, "trim") || !strcmp(n, "textof") || !strcmp(n, "substring"))
            strcpy(out, "text");
        break;
    }
    default:
        break;
    }
}

static void emit_collect_assigned(Stmt **stmts, int n) {
    for (int i = 0; i < n; i++) {
        Stmt *st = stmts[i];
        if (st->kind == S_FUNC) continue;
        if ((st->kind == S_LET || st->kind == S_ASK || st->kind == S_FOR ||
             st->kind == S_ADD || st->kind == S_REMOVE || st->kind == S_SET ||
             st->kind == S_SET_FIELD || st->kind == S_REMOVE_FIELD ||
             (st->kind == S_TRY && st->name[0])) &&
            !is_global_name(st->name))
            emit_add_local(st->name, st->kind == S_LET ? st->type_ann : "");
        emit_collect_assigned(st->body, st->nbody);
        emit_collect_assigned(st->else_body, st->nelse);
    }
}

static void emit_refine_types(Stmt **stmts, int n) {
    for (int i = 0; i < n; i++) {
        Stmt *st = stmts[i];
        if (st->kind == S_LET && !is_global_name(st->name)) {
            char t[MAX_TYPE + 1];
            if (st->type_ann[0]) snprintf(t, sizeof t, "%s", st->type_ann);
            else emit_infer(st->expr, t);
            emit_add_local(st->name, t);
        } else if (st->kind == S_FOR && !is_global_name(st->name)) {
            char t[MAX_TYPE + 1];
            emit_infer(st->expr, t);
            if (!strcmp(t, "list of number")) emit_add_local(st->name, "number");
        }
        emit_refine_types(st->body, st->nbody);
        emit_refine_types(st->else_body, st->nelse);
    }
}

static void emit_begin_func(Stmt *s, Func *f) {
    emit_nlocals = 0;
    emit_in_func = 1;
    emit_cur_func = s;
    emit_num_abi = emit_has_num_abi(f);
    for (int k = 0; k < s->arity; k++)
        emit_add_local(s->params[k], s->param_types[k]);
    emit_collect_assigned(s->body, s->nbody);
    emit_refine_types(s->body, s->nbody);
    /* A second pass lets later lets see earlier inferred types. */
    emit_refine_types(s->body, s->nbody);
}

static void emit_end_func(void) {
    emit_nlocals = 0;
    emit_in_func = 0;
    emit_cur_func = NULL;
    emit_num_abi = 0;
}

static void emit_indent(FILE *out, int indent) {
    for (int i = 0; i < indent; i++) fputs("    ", out);
}

static void emit_release_locals(FILE *out, int indent, const char *keep) {
    for (int i = 0; i < emit_nlocals; i++) {
        if (keep && !strcmp(emit_locals[i], keep)) continue;
        if (!strcmp(emit_ltype[i], "number")) continue;
        emit_indent(out, indent);
        fprintf(out, "uv_release(v_%s);\n", emit_locals[i]);
    }
}

static void emit_boxed_var_ex(FILE *out, const char *name, int clone) {
    int i = emit_local_index(name);
    if (emit_in_func && i >= 0 && !is_global_name(name)) {
        if (!strcmp(emit_ltype[i], "number")) fprintf(out, "uv_num(n_%s)", name);
        else if (clone) fprintf(out, "uv_clone(v_%s)", name);
        else fprintf(out, "v_%s", name);
        return;
    }
    fprintf(out, "uv_get(\"%s\")", name);
}
static void emit_boxed_var(FILE *out, const char *name) {
    emit_boxed_var_ex(out, name, 1);
}
static void emit_borrow_expr(FILE *out, Expr *e) {
    if (e && e->kind == E_VAR) {
        emit_boxed_var_ex(out, e->text, 0);
        return;
    }
    emit_expr(out, e);
}

static void emit_unary_uval(FILE *out, const char *fn, Expr *a) {
    fprintf(out, "({ UVal _a = ");
    emit_expr(out, a);
    fprintf(out, "; UVal _r = %s(_a); uv_release(_a); _r; })", fn);
}
static void emit_binary_uval(FILE *out, const char *fn, Expr *a, Expr *b) {
    fprintf(out, "({ UVal _a = ");
    emit_expr(out, a);
    fprintf(out, "; UVal _b = ");
    emit_expr(out, b);
    fprintf(out, "; UVal _r = %s(_a, _b); uv_release(_a); uv_release(_b); _r; })", fn);
}
static void emit_ternary_uval(FILE *out, const char *fn, Expr *a, Expr *b, Expr *c) {
    fprintf(out, "({ UVal _a = ");
    emit_expr(out, a);
    fprintf(out, "; UVal _b = ");
    emit_expr(out, b);
    fprintf(out, "; UVal _c = ");
    emit_expr(out, c);
    fprintf(out, "; UVal _r = %s(_a, _b, _c); uv_release(_a); uv_release(_b); uv_release(_c); _r; })", fn);
}

static void emit_expr(FILE *out, Expr *e) {
    if (!e) { fputs("uv_num(0)", out); return; }
    switch (e->kind) {
    case E_NUM:
        fprintf(out, "uv_num(%.17g)", e->num);
        break;
    case E_STR:
        fputs("uv_str(", out);
        emit_c_string(out, e->text);
        fputc(')', out);
        break;
    case E_NULL:
        fputs("uv_null()", out);
        break;
    case E_VAR:
        emit_boxed_var(out, e->text);
        break;
    case E_LIST:
        fputs("({ UVal _l = uv_list(); ", out);
        for (int i = 0; i < e->nchildren; i++) {
            fputs("{ UVal _it = ", out);
            emit_expr(out, e->children[i]);
            fputs("; uv_list_push(&_l, _it); uv_release(_it); } ", out);
        }
        fputs("_l; })", out);
        break;
    case E_RECORD:
        fputs("({ UVal _r = uv_rec(); ", out);
        for (int i = 0; i + 1 < e->nchildren; i += 2) {
            fputs("{ UVal _k = ", out);
            emit_expr(out, e->children[i]);
            fputs("; UVal _v = ", out);
            emit_expr(out, e->children[i + 1]);
            fputs("; uv_set_field(&_r, _k, _v); uv_release(_k); uv_release(_v); } ", out);
        }
        fputs("_r; })", out);
        break;
    case E_UNARY:
        if (!strcmp(e->text, "not")) {
            emit_unary_uval(out, "uv_not", e->left);
        } else if (!strcmp(e->text, "-")) {
            emit_unary_uval(out, "uv_neg", e->left);
        } else {
            emit_expr(out, e->left);
        }
        break;
    case E_BINARY:
        if (!strcmp(e->text, "and")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->left);
            fputs("; UVal _r; if (!uv_truthy(_a)) _r = uv_num(0); else { UVal _b = ", out);
            emit_expr(out, e->right);
            fputs("; _r = uv_num(uv_truthy(_b)); uv_release(_b); } uv_release(_a); _r; })", out);
        } else if (!strcmp(e->text, "or")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->left);
            fputs("; UVal _r; if (uv_truthy(_a)) _r = uv_num(1); else { UVal _b = ", out);
            emit_expr(out, e->right);
            fputs("; _r = uv_num(uv_truthy(_b)); uv_release(_b); } uv_release(_a); _r; })", out);
        } else if (!strcmp(e->text, "+")) {
            emit_binary_uval(out, "uv_add", e->left, e->right);
        } else if (!strcmp(e->text, "-")) {
            emit_binary_uval(out, "uv_sub", e->left, e->right);
        } else if (!strcmp(e->text, "*")) {
            emit_binary_uval(out, "uv_mul", e->left, e->right);
        } else if (!strcmp(e->text, "/")) {
            emit_binary_uval(out, "uv_div", e->left, e->right);
        } else if (!strcmp(e->text, "%")) {
            emit_binary_uval(out, "uv_mod", e->left, e->right);
        } else if (!strcmp(e->text, "contains")) {
            emit_binary_uval(out, "uv_contains", e->left, e->right);
        } else if (!strcmp(e->text, "starts")) {
            emit_binary_uval(out, "uv_starts", e->left, e->right);
        } else if (!strcmp(e->text, "ends")) {
            emit_binary_uval(out, "uv_ends", e->left, e->right);
        } else if (!strcmp(e->text, "matches")) {
            emit_binary_uval(out, "uv_matches", e->left, e->right);
        } else {
            fputs("({ UVal _a = ", out); emit_expr(out, e->left);
            fputs("; UVal _b = ", out); emit_expr(out, e->right);
            fprintf(out, "; UVal _r = uv_cmp(\"%s\", _a, _b); uv_release(_a); uv_release(_b); _r; })", e->text);
        }
        break;
    case E_CALL: {
        Func *f = find_func(e->text);
        if (f && f->variadic) {
            int fixed = f->arity - 1;
            fputs("({ ", out);
            for (int i = 0; i < fixed; i++) {
                fprintf(out, "UVal _fa%d = ", i);
                emit_expr(out, e->children[i]);
                fputs("; ", out);
            }
            fputs("UVal _va = uv_list(); ", out);
            for (int i = fixed; i < e->nchildren; i++) {
                fputs("{ UVal _ai = ", out);
                emit_expr(out, e->children[i]);
                fputs("; uv_list_push(&_va, _ai); uv_release(_ai); } ", out);
            }
            fprintf(out, "UVal _r = %s(", emit_cname(e->text));
            for (int i = 0; i < fixed; i++)
                fprintf(out, "_fa%d, ", i);
            fputs("_va); uv_release(_va); ", out);
            for (int i = 0; i < fixed; i++)
                fprintf(out, "uv_release(_fa%d); ", i);
            fputs("_r; })", out);
        } else if (emit_has_num_abi(f)) {
            fputs("({ ", out);
            for (int i = 0; i < e->nchildren; i++) {
                if (i < f->arity && !strcmp(f->param_types[i], "number")) {
                    fprintf(out, "UVal _ca%d = ", i);
                    emit_expr(out, e->children[i]);
                    fprintf(out, "; double _na%d = uv_as_num(_ca%d); uv_release(_ca%d); ", i, i, i);
                } else {
                    fprintf(out, "UVal _ca%d = ", i);
                    emit_expr(out, e->children[i]);
                    fputs("; ", out);
                }
            }
            fprintf(out, "UVal _r = uv_from_num(%s_num(", e->text);
            for (int i = 0; i < e->nchildren; i++) {
                if (i) fputs(", ", out);
                if (i < f->arity && !strcmp(f->param_types[i], "number"))
                    fprintf(out, "_na%d", i);
                else
                    fprintf(out, "_ca%d", i);
            }
            fputs(")); ", out);
            for (int i = 0; i < e->nchildren; i++) {
                if (!(i < f->arity && !strcmp(f->param_types[i], "number")))
                    fprintf(out, "uv_release(_ca%d); ", i);
            }
            fputs("_r; })", out);
        } else if (e->nchildren == 0) {
            fprintf(out, "%s()", emit_cname(e->text));
        } else {
            fputs("({ ", out);
            for (int i = 0; i < e->nchildren; i++) {
                fprintf(out, "UVal _ca%d = ", i);
                emit_expr(out, e->children[i]);
                fputs("; ", out);
            }
            fprintf(out, "UVal _r = %s(", emit_cname(e->text));
            for (int i = 0; i < e->nchildren; i++) {
                if (i) fputs(", ", out);
                fprintf(out, "_ca%d", i);
            }
            fputs("); ", out);
            for (int i = 0; i < e->nchildren; i++)
                fprintf(out, "uv_release(_ca%d); ", i);
            fputs("_r; })", out);
        }
        break;
    }
    case E_BUILTIN: {
        const char *n = e->text;
        if (!strcmp(n, "length")) emit_unary_uval(out, "uv_length", e->children[0]);
        else if (!strcmp(n, "item")) emit_binary_uval(out, "uv_item", e->children[0], e->children[1]);
        else if (!strcmp(n, "byte")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->children[0]);
            fputs("; UVal _b = ", out); emit_expr(out, e->children[1]);
            fputs("; UVal _r = uv_num(uv_byte(_a, _b)); uv_release(_a); uv_release(_b); _r; })", out);
        }
        else if (!strcmp(n, "first")) emit_unary_uval(out, "uv_first", e->children[0]);
        else if (!strcmp(n, "last")) emit_unary_uval(out, "uv_last", e->children[0]);
        else if (!strcmp(n, "field")) emit_binary_uval(out, "uv_field", e->children[0], e->children[1]);
        else if (!strcmp(n, "fields")) emit_unary_uval(out, "uv_fields", e->children[0]);
        else if (!strcmp(n, "uppercase")) emit_unary_uval(out, "uv_upper", e->children[0]);
        else if (!strcmp(n, "lowercase")) emit_unary_uval(out, "uv_lower", e->children[0]);
        else if (!strcmp(n, "trim")) emit_unary_uval(out, "uv_trim", e->children[0]);
        else if (!strcmp(n, "split")) emit_binary_uval(out, "uv_split", e->children[0], e->children[1]);
        else if (!strcmp(n, "join")) emit_binary_uval(out, "uv_join", e->children[0], e->children[1]);
        else if (!strcmp(n, "replace")) emit_ternary_uval(out, "uv_replace", e->children[0], e->children[1], e->children[2]);
        else if (!strcmp(n, "substring")) emit_ternary_uval(out, "uv_substring", e->children[0], e->children[1], e->children[2]);
        else if (!strcmp(n, "numberof")) emit_unary_uval(out, "uv_number_of", e->children[0]);
        else if (!strcmp(n, "textof")) emit_unary_uval(out, "uv_text_of", e->children[0]);
        else if (!strcmp(n, "json")) emit_unary_uval(out, "uv_json_of", e->children[0]);
        else if (!strcmp(n, "parsejson")) emit_unary_uval(out, "uv_parse_json", e->children[0]);
        else if (!strcmp(n, "find")) emit_binary_uval(out, "uv_find", e->children[0], e->children[1]);
        else if (!strcmp(n, "findall")) emit_binary_uval(out, "uv_findall", e->children[0], e->children[1]);
        else if (!strcmp(n, "extract")) emit_binary_uval(out, "uv_extract", e->children[0], e->children[1]);
        else if (!strcmp(n, "replacematching")) emit_ternary_uval(out, "uv_replace_matching", e->children[0], e->children[1], e->children[2]);
        else if (!strcmp(n, "read")) emit_unary_uval(out, "uv_read_file", e->children[0]);
        else if (!strcmp(n, "readlines")) emit_unary_uval(out, "uv_read_lines", e->children[0]);
        else if (!strcmp(n, "fileexists")) emit_unary_uval(out, "uv_file_exists", e->children[0]);
        else if (!strcmp(n, "now")) fputs("uv_now()", out);
        else if (!strcmp(n, "today")) fputs("uv_today()", out);
        else if (!strcmp(n, "date")) emit_unary_uval(out, "uv_date", e->children[0]);
        else if (!strcmp(n, "moment")) emit_unary_uval(out, "uv_moment", e->children[0]);
        else if (!strcmp(n, "datetext")) emit_unary_uval(out, "uv_date_text", e->children[0]);
        else if (!strcmp(n, "timetext")) emit_unary_uval(out, "uv_time_text", e->children[0]);
        else if (!strcmp(n, "monthname")) emit_unary_uval(out, "uv_month_name", e->children[0]);
        else if (!strcmp(n, "timestamp")) emit_unary_uval(out, "uv_timestamp", e->children[0]);
        else if (!strcmp(n, "momenttimestamp")) emit_unary_uval(out, "uv_moment_at", e->children[0]);
        else if (!strcmp(n, "year") || !strcmp(n, "month") || !strcmp(n, "day") ||
                 !strcmp(n, "hour") || !strcmp(n, "minute") || !strcmp(n, "second") ||
                 !strcmp(n, "weekday")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->children[0]);
            fprintf(out, "; UVal _r = uv_time_part(\"%s\", _a); uv_release(_a); _r; })", n);
        }
        else if (!strcmp(n, "between")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->children[1]);
            fputs("; UVal _b = ", out); emit_expr(out, e->children[2]);
            fputs("; UVal _r = uv_between(", out); emit_c_string(out, e->children[0]->text);
            fputs(", _a, _b); uv_release(_a); uv_release(_b); _r; })", out);
        }
        else if (!strcmp(n, "httpget")) emit_binary_uval(out, "uv_http_get", e->children[0], e->children[1]);
        else if (!strcmp(n, "httppost")) emit_ternary_uval(out, "uv_http_post", e->children[0], e->children[1], e->children[2]);
        else if (!strcmp(n, "httppostjson")) emit_ternary_uval(out, "uv_http_post_json", e->children[0], e->children[1], e->children[2]);
        else if (!strcmp(n, "httpgetall")) emit_unary_uval(out, "uv_http_get_all", e->children[0]);
        else if (!strcmp(n, "starthttpget")) emit_unary_uval(out, "uv_start_http_get", e->children[0]);
        else if (!strcmp(n, "finish")) emit_unary_uval(out, "uv_finish", e->children[0]);
        else if (!strcmp(n, "arguments")) fputs("uv_arguments()", out);
        else { fprintf(out, "uv_num(0) /* unsupported builtin %s */", n); }
        break;
    }
    }
}

static int emit_can_num(Expr *e) {
    if (!e) return 0;
    char t[MAX_TYPE + 1];
    emit_infer(e, t);
    return !strcmp(t, "number");
}

/* Unboxed numeric emission. Falls back to boxed + uv_as_num. */
static int emit_num_expr(FILE *out, Expr *e) {
    if (!e) { fputs("0", out); return 1; }
    if (e->kind == E_NUM) { fprintf(out, "%.17g", e->num); return 1; }
    if (e->kind == E_VAR) {
        if (emit_local_is_num(e->text)) { fprintf(out, "n_%s", e->text); return 1; }
        fputs("uv_as_num(", out); emit_boxed_var(out, e->text); fputc(')', out);
        return 1;
    }
    if (e->kind == E_UNARY && !strcmp(e->text, "-")) {
        fputs("uv_nn_neg(", out); emit_num_expr(out, e->left); fputc(')', out); return 1;
    }
    if (e->kind == E_UNARY && !strcmp(e->text, "not")) {
        fputs("((", out); emit_num_expr(out, e->left); fputs(") == 0)", out); return 1;
    }
    if (e->kind == E_BINARY && (!strcmp(e->text, "+") || !strcmp(e->text, "-") ||
        !strcmp(e->text, "*") || !strcmp(e->text, "/") || !strcmp(e->text, "%"))) {
        const char *fn = !strcmp(e->text, "+") ? "uv_nn_add" :
                         !strcmp(e->text, "-") ? "uv_nn_sub" :
                         !strcmp(e->text, "*") ? "uv_nn_mul" :
                         !strcmp(e->text, "/") ? "uv_nn_div" : "uv_nn_mod";
        /* Text concatenation is not numeric. */
        if (!strcmp(e->text, "+") && !emit_can_num(e)) {
            fputs("uv_as_num(", out); emit_expr(out, e); fputc(')', out); return 1;
        }
        fprintf(out, "%s(", fn);
        emit_num_expr(out, e->left);
        fputs(", ", out);
        emit_num_expr(out, e->right);
        fputc(')', out);
        return 1;
    }
    if (e->kind == E_BINARY && (!strcmp(e->text, "<") || !strcmp(e->text, ">") ||
        !strcmp(e->text, "<=") || !strcmp(e->text, ">=") || !strcmp(e->text, "==") ||
        !strcmp(e->text, "!="))) {
        if (emit_can_num(e->left) && emit_can_num(e->right)) {
            fputc('(', out);
            emit_num_expr(out, e->left);
            fprintf(out, " %s ", e->text);
            emit_num_expr(out, e->right);
            fputc(')', out);
            return 1;
        }
    }
    if (e->kind == E_BINARY && (!strcmp(e->text, "and") || !strcmp(e->text, "or"))) {
        fputc('(', out);
        emit_num_expr(out, e->left);
        fputs(!strcmp(e->text, "and") ? " && " : " || ", out);
        emit_num_expr(out, e->right);
        fputc(')', out);
        return 1;
    }
    if (e->kind == E_CALL) {
        Func *f = find_func(e->text);
        if (emit_has_num_abi(f)) {
            fprintf(out, "%s_num(", e->text);
            for (int i = 0; i < e->nchildren; i++) {
                if (i) fputs(", ", out);
                if (i < f->arity && !strcmp(f->param_types[i], "number"))
                    emit_num_expr(out, e->children[i]);
                else
                    emit_expr(out, e->children[i]);
            }
            fputc(')', out);
            return 1;
        }
    }
    if (e->kind == E_BUILTIN) {
        if (!strcmp(e->text, "length")) {
            fputs("uv_length_num(", out); emit_borrow_expr(out, e->children[0]); fputc(')', out);
            return 1;
        }
        if (!strcmp(e->text, "byte")) {
            fputs("uv_byte(", out); emit_expr(out, e->children[0]); fputs(", ", out);
            emit_borrow_expr(out, e->children[1]); fputc(')', out);
            return 1;
        }
        if (!strcmp(e->text, "item") && e->nchildren >= 2) {
            char src[MAX_TYPE + 1];
            emit_infer(e->children[1], src);
            if (!strcmp(src, "list of number") ||
                (e->children[1]->kind == E_VAR && emit_local_is_list_num(e->children[1]->text))) {
                fputs("uv_list_get_num(", out);
                emit_borrow_expr(out, e->children[1]);
                fputs(", ", out);
                emit_num_expr(out, e->children[0]);
                fputc(')', out);
                return 1;
            }
        }
        if (!strcmp(e->text, "numberof")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->children[0]);
            fputs("; UVal _n = uv_number_of(_a); double _r = uv_as_num(_n); uv_release(_n); uv_release(_a); _r; })", out);
            return 1;
        }
    }
    fputs("({ UVal _x = ", out);
    emit_expr(out, e);
    fputs("; double _r = uv_as_num(_x); uv_release(_x); _r; })", out);
    return 1;
}

static void emit_assign_local(FILE *out, const char *name, Expr *e) {
    int i = emit_local_index(name);
    if (i >= 0 && !is_global_name(name)) {
        if (!strcmp(emit_ltype[i], "number")) {
            fprintf(out, "n_%s = ", name);
            emit_num_expr(out, e);
            fputs(";\n", out);
        } else {
            fputs("{ UVal _v = ", out);
            emit_expr(out, e);
            fprintf(out, "; uv_release(v_%s); v_%s = _v; }\n", name, name);
        }
        return;
    }
    fputs("{ UVal _v = ", out);
    emit_expr(out, e);
    fprintf(out, "; uv_set(\"%s\", _v); uv_release(_v); }\n", name);
}

static void emit_num_stmts(FILE *out, Stmt **stmts, int n, int indent) {
    for (int i = 0; i < n; i++) {
        Stmt *s = stmts[i];
        emit_indent(out, indent);
        switch (s->kind) {
        case S_LET:
        case S_GLOBAL:
            emit_assign_local(out, s->name, s->expr);
            break;
        case S_FUNC:
            fputs(";\n", out);
            break;
        case S_GIVE:
            fputs("{ double _r = ", out);
            emit_num_expr(out, s->expr);
            fputs(";\n", out);
            if (emit_in_func) emit_release_locals(out, indent + 1, NULL);
            emit_indent(out, indent + 1);
            fputs("return _r; }\n", out);
            break;
        case S_WHEN:
            fputs("if (", out); emit_num_expr(out, s->expr); fputs(") {\n", out);
            emit_num_stmts(out, s->body, s->nbody, indent + 1);
            emit_indent(out, indent); fputs("}", out);
            if (s->nelse) {
                fputs(" else {\n", out);
                emit_num_stmts(out, s->else_body, s->nelse, indent + 1);
                emit_indent(out, indent); fputs("}", out);
            }
            fputc('\n', out);
            break;
        case S_WHILE:
            fputs("while (", out); emit_num_expr(out, s->expr); fputs(") {\n", out);
            emit_num_stmts(out, s->body, s->nbody, indent + 1);
            emit_indent(out, indent); fputs("}\n", out);
            break;
        case S_REPEAT: {
            int id = emit_tmp++;
            fprintf(out, "{ double _n%d = ", id); emit_num_expr(out, s->expr);
            fprintf(out, "; for (double _i%d = 0; _i%d < _n%d; _i%d += 1) {\n", id, id, id, id);
            emit_num_stmts(out, s->body, s->nbody, indent + 1);
            emit_indent(out, indent); fputs("} }\n", out);
            break;
        }
        case S_FOR: {
            int id = emit_tmp++;
            fprintf(out, "{ UVal _seq%d = ", id); emit_expr(out, s->expr);
            fprintf(out, "; UVal _snap%d = uv_for_snapshot(_seq%d); int _len%d = (int)uv_length_num(_snap%d);\n",
                    id, id, id, id);
            emit_indent(out, indent);
            fprintf(out, "for (int _k%d = 1; _k%d <= _len%d; _k%d++) {\n", id, id, id, id);
            emit_indent(out, indent + 1);
            if (emit_local_is_num(s->name))
                fprintf(out, "n_%s = uv_list_get_num(_snap%d, _k%d);\n", s->name, id, id);
            else if (emit_local_index(s->name) >= 0)
                fprintf(out, "uv_release(v_%s); v_%s = uv_item(uv_num(_k%d), _snap%d);\n",
                        s->name, s->name, id, id);
            else
                fprintf(out, "{ UVal _it = uv_item(uv_num(_k%d), _snap%d); uv_set(\"%s\", _it); uv_release(_it); }\n",
                        id, id, s->name);
            emit_num_stmts(out, s->body, s->nbody, indent + 1);
            emit_indent(out, indent);
            fprintf(out, "} uv_release(_seq%d); uv_release(_snap%d); }\n", id, id);
            break;
        }
        case S_SHOW:
            fputs("uv_show_begin(); ", out);
            for (int k = 0; k < s->nexprs; k++) {
                if (emit_can_num(s->exprs[k])) {
                    fprintf(out, "uv_show_value(uv_num(");
                    emit_num_expr(out, s->exprs[k]);
                    fprintf(out, "), %d); ", k > 0);
                } else {
                    fputs("{ UVal _sv = ", out);
                    emit_expr(out, s->exprs[k]);
                    fprintf(out, "; uv_show_value(_sv, %d); uv_release(_sv); } ", k > 0);
                }
            }
            fputs("uv_show_end();\n", out);
            break;
        case S_ADD:
            if (emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                if (emit_can_num(s->expr) && emit_local_is_list_num(s->name)) {
                    fprintf(out, "uv_list_push_num(&v_%s, ", s->name);
                    emit_num_expr(out, s->expr);
                    fputs(");\n", out);
                } else {
                    fputs("{ UVal _v = ", out);
                    emit_expr(out, s->expr);
                    fprintf(out, "; uv_list_push(&v_%s, _v); uv_release(_v); }\n", s->name);
                }
            } else {
                fputs("{ UVal _v = ", out);
                emit_expr(out, s->expr);
                fprintf(out, "; UVal *_tp = uv_get_mut(\"%s\"); if (uv_kind(*_tp) == UV_TIME) { UVal _n = uv_add(*_tp, _v); uv_release(*_tp); *_tp = _n; } else { uv_list_push(_tp, _v); } uv_release(_v); }\n",
                        s->name);
            }
            break;
        case S_SET:
            if (emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                if (emit_local_is_list_num(s->name) && emit_can_num(s->expr2)) {
                    fprintf(out, "uv_list_set_num(&v_%s, ", s->name);
                    emit_num_expr(out, s->expr);
                    fputs(", ", out);
                    emit_num_expr(out, s->expr2);
                    fputs(");\n", out);
                } else {
                    fprintf(out, "{ UVal _i = ");
                    emit_expr(out, s->expr);
                    fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
                    fprintf(out, "; uv_set_item(&v_%s, _i, _v); uv_release(_i); uv_release(_v); }\n", s->name);
                }
            } else {
                fputs("{ UVal _i = ", out);
                emit_expr(out, s->expr);
                fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
                fprintf(out, "; uv_set_item(uv_get_mut(\"%s\"), _i, _v); uv_release(_i); uv_release(_v); }\n", s->name);
            }
            break;
        case S_BREAK:
            fputs("break;\n", out);
            break;
        case S_CONTINUE:
            fputs("continue;\n", out);
            break;
        case S_EXPR:
            fputs("{ UVal _v = ", out); emit_expr(out, s->expr);
            fputs("; uv_release(_v); }\n", out);
            break;
        case S_EXIT:
            if (s->expr) {
                fputs("uv_exit((int)", out); emit_num_expr(out, s->expr); fputs(");\n", out);
            } else fputs("uv_exit(0);\n", out);
            break;
        default:
            /* Remaining statements use the boxed emitter with locals. */
            emit_stmts_c(out, &s, 1, indent, 1);
            break;
        }
    }
}

static void emit_store_name(FILE *out, const char *name) {
    int i = emit_local_index(name);
    if (emit_in_func && i >= 0 && !is_global_name(name)) {
        if (!strcmp(emit_ltype[i], "number"))
            fprintf(out, "n_%s = uv_as_num(_v); uv_release(_v)", name);
        else
            fprintf(out, "uv_release(v_%s); v_%s = _v", name, name);
        return;
    }
    fprintf(out, "uv_set(\"%s\", _v); uv_release(_v)", name);
}

static void emit_stmts_c(FILE *out, Stmt **stmts, int n, int indent, int in_function) {
    for (int i = 0; i < n; i++) {
        Stmt *s = stmts[i];
        emit_indent(out, indent);
        switch (s->kind) {
        case S_LET:
        case S_GLOBAL:
            if (s->expr && s->expr->kind == E_BINARY && !strcmp(s->expr->text, "+") &&
                s->expr->left && s->expr->left->kind == E_VAR &&
                !strcmp(s->expr->left->text, s->name)) {
                int li = emit_local_index(s->name);
                if (emit_in_func && li >= 0 && !is_global_name(s->name) &&
                    strcmp(emit_ltype[li], "number") != 0) {
                    fputs("{ UVal _rhs = ", out);
                    emit_expr(out, s->expr->right);
                    fprintf(out, "; uv_append_inplace(&v_%s, _rhs); uv_release(_rhs); }\n", s->name);
                    break;
                } else if (!(emit_in_func && li >= 0 && !is_global_name(s->name))) {
                    fputs("{ UVal _rhs = ", out);
                    emit_expr(out, s->expr->right);
                    fprintf(out, "; uv_append_inplace(uv_get_mut(\"%s\"), _rhs); uv_release(_rhs); }\n", s->name);
                    break;
                }
            }
            fputs("{ UVal _v = ", out);
            emit_expr(out, s->expr);
            fputs("; ", out);
            emit_store_name(out, s->name);
            fputs("; }\n", out);
            break;
        case S_SHOW:
            fputs("uv_show_begin();\n", out);
            for (int k = 0; k < s->nexprs; k++) {
                emit_indent(out, indent);
                fputs("{ UVal _v = ", out);
                emit_expr(out, s->exprs[k]);
                fprintf(out, "; uv_show_value(_v, %d); uv_release(_v); }\n", k > 0);
            }
            emit_indent(out, indent);
            fputs("uv_show_end();\n", out);
            break;
        case S_GIVE:
            if (!in_function) { fputs("uv_die(\"give outside a function\");\n", out); break; }
            fputs("{ UVal _r = ", out);
            emit_expr(out, s->expr);
            fputs(";\n", out);
            emit_release_locals(out, indent + 1, NULL);
            emit_indent(out, indent + 1);
            fputs("return _r; }\n", out);
            break;
        case S_WHEN:
            fputs("{ UVal _c = ", out); emit_expr(out, s->expr);
            fputs("; int _t = uv_truthy(_c); uv_release(_c); if (_t) {\n", out);
            emit_stmts_c(out, s->body, s->nbody, indent + 1, in_function);
            emit_indent(out, indent); fputs("}", out);
            if (s->nelse) {
                fputs(" else {\n", out);
                emit_stmts_c(out, s->else_body, s->nelse, indent + 1, in_function);
                emit_indent(out, indent); fputs("}", out);
            }
            fputs(" }\n", out);
            break;
        case S_WHILE:
            fputs("for (;;) {\n", out);
            emit_indent(out, indent + 1);
            fputs("{ UVal _c = ", out); emit_expr(out, s->expr);
            fputs("; int _t = uv_truthy(_c); uv_release(_c); if (!_t) break; }\n", out);
            emit_stmts_c(out, s->body, s->nbody, indent + 1, in_function);
            emit_indent(out, indent); fputs("}\n", out);
            break;
        case S_REPEAT: {
            int id = emit_tmp++;
            fprintf(out, "{ UVal _n%d = ", id); emit_expr(out, s->expr);
            fprintf(out, "; double _i%d = 0; while (_i%d < uv_as_num(_n%d)) {\n", id, id, id);
            emit_stmts_c(out, s->body, s->nbody, indent + 1, in_function);
            emit_indent(out, indent + 1); fprintf(out, "_i%d += 1;\n", id);
            emit_indent(out, indent); fprintf(out, "} uv_release(_n%d); }\n", id);
            break;
        }
        case S_FOR: {
            int id = emit_tmp++;
            fprintf(out, "{ UVal _seq%d = ", id); emit_expr(out, s->expr);
            fprintf(out, "; UVal _snap%d = uv_for_snapshot(_seq%d); UVal _len%d = uv_length(_snap%d); for (int _k%d = 1; _k%d <= (int)uv_as_num(_len%d); _k%d++) {\n",
                    id, id, id, id, id, id, id, id);
            emit_indent(out, indent + 1);
            fprintf(out, "{ UVal _it = uv_item(uv_num(_k%d), _snap%d); ", id, id);
            if (emit_in_func && emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                if (emit_local_is_num(s->name))
                    fprintf(out, "n_%s = uv_as_num(_it); uv_release(_it); }\n", s->name);
                else
                    fprintf(out, "uv_release(v_%s); v_%s = _it; }\n", s->name, s->name);
            } else {
                fprintf(out, "uv_set(\"%s\", _it); uv_release(_it); }\n", s->name);
            }
            emit_stmts_c(out, s->body, s->nbody, indent + 1, in_function);
            emit_indent(out, indent); fprintf(out, "} uv_release(_seq%d); uv_release(_snap%d); uv_release(_len%d); }\n", id, id, id);
            break;
        }
        case S_ADD:
            if (emit_in_func && emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                fprintf(out, "{ UVal _v = ");
                emit_expr(out, s->expr);
                fprintf(out, "; uv_list_push(&v_%s, _v); uv_release(_v); }\n", s->name);
            } else {
                fputs("{ UVal _v = ", out);
                emit_expr(out, s->expr);
                fprintf(out, "; UVal *_tp = uv_get_mut(\"%s\"); if (uv_kind(*_tp) == UV_TIME) { UVal _n = uv_add(*_tp, _v); uv_release(*_tp); *_tp = _n; } else { uv_list_push(_tp, _v); } uv_release(_v); }\n",
                        s->name);
            }
            break;
        case S_SET:
            if (emit_in_func && emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                fprintf(out, "{ UVal _i = ");
                emit_expr(out, s->expr);
                fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
                fprintf(out, "; uv_set_item(&v_%s, _i, _v); uv_release(_i); uv_release(_v); }\n", s->name);
            } else {
                fputs("{ UVal _i = ", out);
                emit_expr(out, s->expr);
                fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
                fprintf(out, "; uv_set_item(uv_get_mut(\"%s\"), _i, _v); uv_release(_i); uv_release(_v); }\n", s->name);
            }
            break;
        case S_SET_FIELD:
            if (emit_in_func && emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                fprintf(out, "{ UVal _k = ");
                emit_expr(out, s->expr);
                fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
                fprintf(out, "; uv_set_field(&v_%s, _k, _v); uv_release(_k); uv_release(_v); }\n", s->name);
            } else {
                fputs("{ UVal _k = ", out);
                emit_expr(out, s->expr);
                fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
                fprintf(out, "; uv_set_field(uv_get_mut(\"%s\"), _k, _v); uv_release(_k); uv_release(_v); }\n", s->name);
            }
            break;
        case S_REMOVE:
            if (emit_in_func && emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                fprintf(out, "{ UVal _i = ");
                if (s->expr) emit_expr(out, s->expr); else fputs("uv_num(0)", out);
                fprintf(out, "; uv_remove_item(&v_%s, %d, _i); uv_release(_i); }\n",
                        s->name, s->flag);
            } else {
                fputs("{ UVal _i = ", out);
                if (s->expr) emit_expr(out, s->expr); else fputs("uv_num(0)", out);
                fprintf(out, "; uv_remove_item(uv_get_mut(\"%s\"), %d, _i); uv_release(_i); }\n",
                        s->name, s->flag);
            }
            break;
        case S_REMOVE_FIELD:
            if (emit_in_func && emit_local_index(s->name) >= 0 && !is_global_name(s->name)) {
                fprintf(out, "{ UVal _k = ");
                emit_expr(out, s->expr);
                fprintf(out, "; uv_remove_field(&v_%s, _k); uv_release(_k); }\n", s->name);
            } else {
                fputs("{ UVal _k = ", out);
                emit_expr(out, s->expr);
                fprintf(out, "; uv_remove_field(uv_get_mut(\"%s\"), _k); uv_release(_k); }\n", s->name);
            }
            break;
        case S_WRITE:
            fputs("{ UVal _v = ", out); emit_expr(out, s->expr);
            fputs("; UVal _p = ", out); emit_expr(out, s->expr2);
            fprintf(out, "; uv_write_file(_v, _p, %d); uv_release(_v); uv_release(_p); }\n", s->flag);
            break;
        case S_EXPR:
            fputs("{ UVal _v = ", out); emit_expr(out, s->expr);
            fputs("; uv_release(_v); }\n", out);
            break;
        case S_EXIT:
            if (s->expr) {
                fputs("{ UVal _v = ", out); emit_expr(out, s->expr);
                fputs("; uv_exit((int)uv_as_num(_v)); }\n", out);
            } else fputs("uv_exit(0);\n", out);
            break;
        case S_WAIT:
            fputs("{ UVal _v = ", out); emit_expr(out, s->expr);
            fputs("; uv_wait(_v); uv_release(_v); }\n", out);
            break;
        case S_TRY:
            fputs("uv_try_push();\n", out);
            emit_indent(out, indent);
            fputs("if (setjmp(*(jmp_buf *)uv_try_buf()) == 0) {\n", out);
            emit_stmts_c(out, s->body, s->nbody, indent + 1, in_function);
            emit_indent(out, indent + 1); fputs("uv_try_pop();\n", out);
            emit_indent(out, indent); fputs("} else {\n", out);
            emit_indent(out, indent + 1); fputs("{ UVal _m = uv_try_message(); uv_try_pop();\n", out);
            if (s->name[0]) {
                emit_indent(out, indent + 1);
                if (emit_in_func && emit_local_index(s->name) >= 0 && !is_global_name(s->name))
                    fprintf(out, "uv_release(v_%s); v_%s = _m;\n", s->name, s->name);
                else
                    fprintf(out, "uv_set(\"%s\", _m); uv_release(_m);\n", s->name);
            } else {
                emit_indent(out, indent + 1); fputs("uv_release(_m);\n", out);
            }
            emit_indent(out, indent + 1); fputs("}\n", out);
            emit_stmts_c(out, s->else_body, s->nelse, indent + 1, in_function);
            emit_indent(out, indent); fputs("}\n", out);
            break;
        case S_FUNC:
            break; /* emitted separately */
        case S_SERVE:
            fputs("uv_die(\"serve website is not available in this compiled runtime yet\");\n", out);
            break;
        case S_BREAK:
            fputs("break;\n", out);
            break;
        case S_CONTINUE:
            fputs("continue;\n", out);
            break;
        case S_ASK:
            fputs("uv_die(\"ask is not available in this compiled runtime yet\");\n", out);
            break;
        default:
            fputs("/* skipped statement */\n", out);
            break;
        }
    }
}

static void emit_decl_locals(FILE *out, int indent) {
    for (int i = 0; i < emit_nlocals; i++) {
        emit_indent(out, indent);
        if (!strcmp(emit_ltype[i], "number"))
            fprintf(out, "double n_%s __attribute__((unused)) = 0;\n", emit_locals[i]);
        else
            fprintf(out, "UVal v_%s __attribute__((unused)) = uv_null();\n", emit_locals[i]);
    }
}

static int emit_is_param(Stmt *s, const char *name) {
    for (int k = 0; k < s->arity; k++)
        if (!strcmp(s->params[k], name)) return 1;
    return 0;
}

static void emit_bind_params(FILE *out, Stmt *s) {
    for (int k = 0; k < s->arity; k++) {
        if (!strcmp(emit_ltype[emit_local_index(s->params[k])], "number") && emit_num_abi &&
            !strcmp(s->param_types[k], "number"))
            fprintf(out, "    n_%s = p_%s;\n", s->params[k], s->params[k]);
        else if (emit_local_is_num(s->params[k]))
            fprintf(out, "    n_%s = uv_as_num(p_%s);\n", s->params[k], s->params[k]);
        else
            fprintf(out, "    v_%s = uv_clone(p_%s);\n", s->params[k], s->params[k]);
    }
    /* Locals assigned in the function shadow module names and start
     * from the current module value, matching the VM. */
    for (int i = 0; i < emit_nlocals; i++) {
        if (emit_is_param(s, emit_locals[i])) continue;
        fprintf(out, "    { UVal _g; if (uv_try_get(\"%s\", &_g)) { ", emit_locals[i]);
        if (!strcmp(emit_ltype[i], "number"))
            fprintf(out, "n_%s = uv_as_num(_g); uv_release(_g); } }\n", emit_locals[i]);
        else
            fprintf(out, "uv_release(v_%s); v_%s = _g; } }\n", emit_locals[i], emit_locals[i]);
    }
}

static int emit_program_c(FILE *out, Stmt **program, int nprogram) {
    fputs("/* Generated by upi build. */\n", out);
    fputs("#define _GNU_SOURCE\n#include \"upi_rt.h\"\n#include <setjmp.h>\n#include <math.h>\n\n", out);
    for (int i = 0; i < nfuncs; i++) {
        Func *f = funcs[i];
        if (emit_has_num_abi(f)) {
            fprintf(out, "static double %s_num(", f->name);
            for (int k = 0; k < f->arity; k++) {
                if (k) fputs(", ", out);
                if (!strcmp(f->param_types[k], "number"))
                    fprintf(out, "double p_%s", f->params[k]);
                else
                    fprintf(out, "UVal p_%s", f->params[k]);
            }
            if (f->arity == 0) fputs("void", out);
            fputs(");\n", out);
        }
        if (emit_has_num_abi(f))
            fputs("static UVal __attribute__((unused)) ", out);
        else
            fputs("static UVal __attribute__((unused)) ", out);
        fprintf(out, "%s(", emit_cname(f->name));
        for (int k = 0; k < f->arity; k++) {
            if (k) fputs(", ", out);
            fprintf(out, "UVal p_%s", f->params[k]);
        }
        if (f->arity == 0) fputs("void", out);
        fputs(");\n", out);
    }
    fputc('\n', out);
    for (int i = 0; i < nprogram; i++) {
        Stmt *s = program[i];
        if (s->kind != S_FUNC) continue;
        Func *f = find_func(s->name);
        emit_begin_func(s, f);
        if (emit_has_num_abi(f)) {
            fprintf(out, "static double %s_num(", s->name);
            for (int k = 0; k < s->arity; k++) {
                if (k) fputs(", ", out);
                if (!strcmp(s->param_types[k], "number"))
                    fprintf(out, "double p_%s", s->params[k]);
                else
                    fprintf(out, "UVal p_%s", s->params[k]);
            }
            if (s->arity == 0) fputs("void", out);
            fputs(") {\n", out);
            emit_decl_locals(out, 1);
            emit_bind_params(out, s);
            emit_num_stmts(out, s->body, s->nbody, 1);
            emit_release_locals(out, 1, NULL);
            fputs("    return 0;\n}\n\n", out);
        }
        if (emit_has_num_abi(f))
            fputs("static UVal __attribute__((unused)) ", out);
        else
            fputs("static UVal __attribute__((unused)) ", out);
        fprintf(out, "%s(", emit_cname(s->name));
        for (int k = 0; k < s->arity; k++) {
            if (k) fputs(", ", out);
            fprintf(out, "UVal p_%s", s->params[k]);
        }
        if (s->arity == 0) fputs("void", out);
        fputs(") {\n", out);
        if (emit_has_num_abi(f)) {
            fputs("    return uv_from_num(", out);
            fprintf(out, "%s_num(", s->name);
            for (int k = 0; k < s->arity; k++) {
                if (k) fputs(", ", out);
                if (!strcmp(s->param_types[k], "number"))
                    fprintf(out, "uv_as_num(p_%s)", s->params[k]);
                else
                    fprintf(out, "p_%s", s->params[k]);
            }
            fputs("));\n}\n\n", out);
        } else {
            emit_decl_locals(out, 1);
            emit_bind_params(out, s);
            emit_stmts_c(out, s->body, s->nbody, 1, 1);
            emit_release_locals(out, 1, NULL);
            fputs("    return uv_num(0);\n}\n\n", out);
        }
        emit_end_func();
    }
    fputs("int main(int argc, char **argv) {\n", out);
    fputs("    uv_rt_init(argc > 1 ? argc - 1 : 0, argc > 1 ? argv + 1 : argv);\n", out);
    int numeric_top = 0;
    int numeric_ok = 1;
    int has_func = 0;
    for (int i = 0; i < nprogram; i++)
        if (program[i]->kind == S_FUNC) has_func = 1;
    for (int i = 0; i < nprogram; i++) {
        Stmt *s = program[i];
        if (s->kind == S_FUNC) continue;
        if (s->kind == S_LET && !strcmp(s->type_ann, "number")) {
            numeric_top = 1;
            continue;
        }
        if (s->kind == S_WHILE || s->kind == S_REPEAT) continue;
        if (s->kind == S_SHOW) {
            for (int k = 0; k < s->nexprs; k++)
                if (s->exprs[k]->kind == E_STR) numeric_ok = 0;
            continue;
        }
        numeric_ok = 0;
    }
    if (!numeric_ok || has_func) numeric_top = 0;
    emit_nlocals = 0;
    emit_in_func = 1; /* top-level typed numbers become C locals too */
    emit_num_abi = numeric_top;
    if (numeric_top) {
        for (int i = 0; i < nprogram; i++) {
            Stmt *s = program[i];
            if (s->kind == S_LET) emit_add_local(s->name, "number");
        }
        emit_decl_locals(out, 1);
        emit_num_stmts(out, program, nprogram, 1);
    } else {
        emit_in_func = 0;
        emit_stmts_c(out, program, nprogram, 1, 0);
    }
    emit_end_func();
    fputs("    uv_rt_shutdown();\n    return 0;\n}\n", out);
    return 0;
}

static int write_embed_file(const char *path, const unsigned char *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t w = fwrite(data, 1, n, f);
    fclose(f);
    return w == n;
}

static int exe_directory(char *dir, size_t cap) {
    char buf[4096];
#ifdef __APPLE__
    uint32_t n = (uint32_t)sizeof(buf);
    if (_NSGetExecutablePath(buf, &n) != 0) return 0;
    char real[4096];
    if (realpath(buf, real)) snprintf(buf, sizeof buf, "%s", real);
#elif defined(__linux__)
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n < 0) return 0;
    buf[n] = 0;
#else
    return 0;
#endif
    char *slash = strrchr(buf, '/');
    if (!slash) return 0;
    *slash = 0;
    snprintf(dir, cap, "%s", buf[0] ? buf : "/");
    return 1;
}

static int try_runtime_dir(const char *dir, char *rt_c, char *rt_h, char *rx_h, size_t cap) {
    snprintf(rt_c, cap, "%s/upi_rt.c", dir);
    snprintf(rt_h, cap, "%s/upi_rt.h", dir);
    snprintf(rx_h, cap, "%s/upi_regex.h", dir);
    return access(rt_c, R_OK) == 0 && access(rt_h, R_OK) == 0 && access(rx_h, R_OK) == 0;
}

static int find_runtime_sources(char *rt_c, char *rt_h, char *rx_h, size_t cap,
                               char *tmpdir, size_t tmpcap) {
    tmpdir[0] = 0;
    const char *candidates[] = { "native", ".", NULL };
    for (int i = 0; candidates[i]; i++)
        if (try_runtime_dir(candidates[i], rt_c, rt_h, rx_h, cap)) return 1;
    const char *home = getenv("UPI_HOME");
    if (home) {
        char native[1024];
        snprintf(native, sizeof native, "%s/native", home);
        if (try_runtime_dir(native, rt_c, rt_h, rx_h, cap)) return 1;
        if (try_runtime_dir(home, rt_c, rt_h, rx_h, cap)) return 1;
    }
    char edir[4096];
    if (exe_directory(edir, sizeof edir)) {
        if (try_runtime_dir(edir, rt_c, rt_h, rx_h, cap)) return 1;
        char native[4200];
        snprintf(native, sizeof native, "%s/native", edir);
        if (try_runtime_dir(native, rt_c, rt_h, rx_h, cap)) return 1;
    }
#ifdef UPI_RT_EMBED_H
    /* filled below */
#endif
    snprintf(tmpdir, tmpcap, "/tmp/upi-rt-XXXXXX");
    if (!mkdtemp(tmpdir)) return 0;
    snprintf(rt_c, cap, "%s/upi_rt.c", tmpdir);
    snprintf(rt_h, cap, "%s/upi_rt.h", tmpdir);
    snprintf(rx_h, cap, "%s/upi_regex.h", tmpdir);
    if (!write_embed_file(rt_c, upi_embed_rt_c, upi_embed_rt_c_len) ||
        !write_embed_file(rt_h, upi_embed_rt_h, upi_embed_rt_h_len) ||
        !write_embed_file(rx_h, upi_embed_regex_h, upi_embed_regex_h_len))
        return 0;
    return 1;
}

static int build_command(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "build")) return -1;
#ifdef UPI_NO_PROCESS
    fprintf(stderr,
            "error: upi build is native only "
            "(not available in the browser playground)\n");
    return 1;
#else
    const char *src = NULL, *output = NULL;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) output = argv[++i];
        else if (!src) src = argv[i];
        else {
            fprintf(stderr, "error: usage: upi build <file.upi> [-o <output>]\n");
            return 1;
        }
    }
    if (!src) {
        fprintf(stderr, "error: usage: upi build <file.upi> [-o <output>]\n");
        return 1;
    }
    char outbin[1024];
    if (!output) {
        snprintf(outbin, sizeof(outbin), "%s", src);
        char *dot = strrchr(outbin, '.');
        if (dot && !strcmp(dot, ".upi")) *dot = 0;
        else strcat(outbin, ".bin");
        output = outbin;
    }
    upi_reset_state();
    load_program_file(src, 0);
    prescan_functions();
    Stmt **program = NULL;
    int nprogram = 0, pos = 0;
    parse_block(&pos, nlines, -1, &program, &nprogram);
    typecheck_program(program, nprogram);
    collect_globals(program, nprogram);

    char cpath[] = "/tmp/upi-build-XXXXXX.c";
    strcpy(cpath, "/tmp/upi-build-XXXXXX.c");
    int fd = mkstemps(cpath, 2);
    if (fd < 0) {
        fprintf(stderr, "error: cannot create temporary C file\n");
        return 1;
    }
    FILE *out = fdopen(fd, "w");
    emit_program_c(out, program, nprogram);
    fclose(out);
    free_stmts(program, nprogram);

    char rt_c[1024], rt_h[1024], rx_h[1024], tmpdir[256];
    if (!find_runtime_sources(rt_c, rt_h, rx_h, sizeof(rt_c), tmpdir, sizeof tmpdir)) {
        fprintf(stderr, "error: cannot find upi build runtime sources\n");
        unlink(cpath);
        return 1;
    }
    char cmd[4096];
    const char *cc = getenv("CC");
    if (!cc) cc = "cc";
    char *slash = strrchr(rt_c, '/');
    char inc[1024];
    if (slash) {
        size_t n = (size_t)(slash - rt_c);
        memcpy(inc, rt_c, n); inc[n] = 0;
    } else strcpy(inc, ".");
    snprintf(cmd, sizeof(cmd),
             "%s -O2 -Wall -o '%s' '%s' '%s' -I'%s' -lm -pthread",
             cc, output, cpath, rt_c, inc);
    int rc = system(cmd);
    if (!getenv("UPI_KEEP_C")) unlink(cpath);
    else fprintf(stderr, "kept %s\n", cpath);
    if (tmpdir[0]) {
        unlink(rt_c); unlink(rt_h); unlink(rx_h); rmdir(tmpdir);
    }
    if (rc != 0) {
        fprintf(stderr, "error: C compiler failed while building '%s'\n", output);
        return 1;
    }
    return 0;
#endif
}
