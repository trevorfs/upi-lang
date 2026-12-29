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
static int emit_is_number_func(Func *f) {
    if (!f || strcmp(f->ret_type, "number")) return 0;
    if (f->variadic) return 0;
    for (int i = 0; i < f->arity; i++)
        if (strcmp(f->param_types[i], "number")) return 0;
    return 1;
}
static const char *emit_cname(const char *name) {
    static char buf[128];
    snprintf(buf, sizeof(buf), "upi_fn_%s", name);
    return buf;
}

static void emit_expr(FILE *out, Expr *e);
static void emit_stmts_c(FILE *out, Stmt **stmts, int n, int indent, int in_function);

static void emit_indent(FILE *out, int indent) {
    for (int i = 0; i < indent; i++) fputs("    ", out);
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
        fprintf(out, "uv_get(\"%s\")", e->text);
        break;
    case E_LIST:
        fputs("({ UVal _l = uv_list(); ", out);
        for (int i = 0; i < e->nchildren; i++) {
            fputs("uv_list_push(&_l, ", out);
            emit_expr(out, e->children[i]);
            fputs("); ", out);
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
            fputs("uv_not(", out); emit_expr(out, e->left); fputc(')', out);
        } else if (!strcmp(e->text, "-")) {
            fputs("uv_neg(", out); emit_expr(out, e->left); fputc(')', out);
        } else {
            emit_expr(out, e->left);
        }
        break;
    case E_BINARY:
        if (!strcmp(e->text, "and")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->left);
            fputs("; UVal _r = uv_truthy(_a) ? ", out); emit_expr(out, e->right);
            fputs(" : uv_num(0); uv_release(_a); _r; })", out);
        } else if (!strcmp(e->text, "or")) {
            fputs("({ UVal _a = ", out); emit_expr(out, e->left);
            fputs("; UVal _r = uv_truthy(_a) ? uv_num(1) : ", out); emit_expr(out, e->right);
            fputs("; uv_release(_a); _r; })", out);
        } else if (!strcmp(e->text, "+")) {
            fputs("uv_add(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "-")) {
            fputs("uv_sub(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "*")) {
            fputs("uv_mul(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "/")) {
            fputs("uv_div(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "%")) {
            fputs("uv_mod(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "contains")) {
            fputs("uv_contains(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "starts")) {
            fputs("uv_starts(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "ends")) {
            fputs("uv_ends(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else if (!strcmp(e->text, "matches")) {
            fputs("uv_matches(", out); emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        } else {
            fputs("uv_cmp(\"", out); fputs(e->text, out); fputs("\", ", out);
            emit_expr(out, e->left); fputs(", ", out); emit_expr(out, e->right); fputc(')', out);
        }
        break;
    case E_CALL: {
        Func *f = find_func(e->text);
        if (f && f->variadic) {
            int fixed = f->arity - 1;
            fputs("({ UVal _va = uv_list(); ", out);
            for (int i = fixed; i < e->nchildren; i++) {
                fputs("{ UVal _ai = ", out);
                emit_expr(out, e->children[i]);
                fputs("; uv_list_push(&_va, _ai); uv_release(_ai); } ", out);
            }
            fprintf(out, "UVal _r = %s(", emit_cname(e->text));
            for (int i = 0; i < fixed; i++) {
                emit_expr(out, e->children[i]);
                fputs(", ", out);
            }
            fputs("_va); uv_release(_va); _r; })", out);
        } else if (emit_is_number_func(f)) {
            fprintf(out, "uv_from_num(%s_num(", e->text);
            for (int i = 0; i < e->nchildren; i++) {
                if (i) fputs(", ", out);
                fputs("uv_as_num(", out); emit_expr(out, e->children[i]); fputc(')', out);
            }
            fputs("))", out);
        } else {
            fprintf(out, "%s(", emit_cname(e->text));
            for (int i = 0; i < e->nchildren; i++) {
                if (i) fputs(", ", out);
                emit_expr(out, e->children[i]);
            }
            fputc(')', out);
        }
        break;
    }
    case E_BUILTIN: {
        const char *n = e->text;
        if (!strcmp(n, "length")) { fputs("uv_length(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "item")) { fputs("uv_item(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "first")) { fputs("uv_first(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "last")) { fputs("uv_last(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "field")) { fputs("uv_field(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "fields")) { fputs("uv_fields(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "uppercase")) { fputs("uv_upper(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "lowercase")) { fputs("uv_lower(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "trim")) { fputs("uv_trim(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "split")) { fputs("uv_split(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "join")) { fputs("uv_join(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "replace")) { fputs("uv_replace(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputs(", ", out); emit_expr(out, e->children[2]); fputc(')', out); }
        else if (!strcmp(n, "substring")) { fputs("uv_substring(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputs(", ", out); emit_expr(out, e->children[2]); fputc(')', out); }
        else if (!strcmp(n, "numberof")) { fputs("uv_number_of(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "textof")) { fputs("uv_text_of(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "json")) { fputs("uv_json_of(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "parsejson")) { fputs("uv_parse_json(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "find")) { fputs("uv_find(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "findall")) { fputs("uv_findall(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "extract")) { fputs("uv_extract(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "replacematching")) { fputs("uv_replace_matching(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputs(", ", out); emit_expr(out, e->children[2]); fputc(')', out); }
        else if (!strcmp(n, "read")) { fputs("uv_read_file(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "readlines")) { fputs("uv_read_lines(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "fileexists")) { fputs("uv_file_exists(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "now")) fputs("uv_now()", out);
        else if (!strcmp(n, "today")) fputs("uv_today()", out);
        else if (!strcmp(n, "date")) { fputs("uv_date(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "moment")) { fputs("uv_moment(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "datetext")) { fputs("uv_date_text(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "timetext")) { fputs("uv_time_text(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "monthname")) { fputs("uv_month_name(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "timestamp")) { fputs("uv_timestamp(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "momenttimestamp")) { fputs("uv_moment_at(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "year") || !strcmp(n, "month") || !strcmp(n, "day") ||
                 !strcmp(n, "hour") || !strcmp(n, "minute") || !strcmp(n, "second") ||
                 !strcmp(n, "weekday")) {
            fprintf(out, "uv_time_part(\"%s\", ", n); emit_expr(out, e->children[0]); fputc(')', out);
        }
        else if (!strcmp(n, "between")) {
            fputs("uv_between(", out); emit_c_string(out, e->children[0]->text); fputs(", ", out);
            emit_expr(out, e->children[1]); fputs(", ", out); emit_expr(out, e->children[2]); fputc(')', out);
        }
        else if (!strcmp(n, "httpget")) { fputs("uv_http_get(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputc(')', out); }
        else if (!strcmp(n, "httppost")) { fputs("uv_http_post(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputs(", ", out); emit_expr(out, e->children[2]); fputc(')', out); }
        else if (!strcmp(n, "httppostjson")) { fputs("uv_http_post_json(", out); emit_expr(out, e->children[0]); fputs(", ", out); emit_expr(out, e->children[1]); fputs(", ", out); emit_expr(out, e->children[2]); fputc(')', out); }
        else if (!strcmp(n, "httpgetall")) { fputs("uv_http_get_all(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "starthttpget")) { fputs("uv_start_http_get(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "finish")) { fputs("uv_finish(", out); emit_expr(out, e->children[0]); fputc(')', out); }
        else if (!strcmp(n, "arguments")) fputs("uv_arguments()", out);
        else { fprintf(out, "uv_num(0) /* unsupported builtin %s */", n); }
        break;
    }
    }
}

/* Unboxed numeric emission for typed number functions. */
static int emit_num_expr(FILE *out, Expr *e) {
    if (!e) return 0;
    if (e->kind == E_NUM) { fprintf(out, "%.17g", e->num); return 1; }
    if (e->kind == E_VAR) { fprintf(out, "%s", e->text); return 1; }
    if (e->kind == E_UNARY && !strcmp(e->text, "-")) {
        fputc('-', out); fputc('(', out); emit_num_expr(out, e->left); fputc(')', out); return 1;
    }
    if (e->kind == E_BINARY && (!strcmp(e->text, "+") || !strcmp(e->text, "-") ||
        !strcmp(e->text, "*") || !strcmp(e->text, "/") || !strcmp(e->text, "%") ||
        !strcmp(e->text, "<") || !strcmp(e->text, ">") || !strcmp(e->text, "<=") ||
        !strcmp(e->text, ">=") || !strcmp(e->text, "==") || !strcmp(e->text, "!="))) {
        fputc('(', out);
        emit_num_expr(out, e->left);
        if (!strcmp(e->text, "%")) {
            /* rewritten after operands */
        }
        fprintf(out, " %s ", e->text);
        emit_num_expr(out, e->right);
        fputc(')', out);
        return 1;
    }
    if (e->kind == E_CALL) {
        Func *f = find_func(e->text);
        if (emit_is_number_func(f)) {
            fprintf(out, "%s_num(", e->text);
            for (int i = 0; i < e->nchildren; i++) {
                if (i) fputs(", ", out);
                emit_num_expr(out, e->children[i]);
            }
            fputc(')', out);
            return 1;
        }
    }
    /* fallback through boxed path */
    fputs("uv_as_num(", out);
    emit_expr(out, e);
    fputc(')', out);
    return 1;
}

static void emit_num_stmts(FILE *out, Stmt **stmts, int n, int indent) {
    for (int i = 0; i < n; i++) {
        Stmt *s = stmts[i];
        emit_indent(out, indent);
        switch (s->kind) {
        case S_LET:
        case S_FUNC:
            if (s->kind == S_FUNC) { fputs(";\n", out); break; }
            fprintf(out, "%s = ", s->name);
            emit_num_expr(out, s->expr);
            fputs(";\n", out);
            break;
        case S_GIVE:
            fputs("return ", out);
            emit_num_expr(out, s->expr);
            fputs(";\n", out);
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
        case S_SHOW:
            fputs("uv_show_begin(); ", out);
            for (int k = 0; k < s->nexprs; k++) {
                fprintf(out, "uv_show_value(uv_num(");
                emit_num_expr(out, s->exprs[k]);
                fprintf(out, "), %d); ", k > 0);
            }
            fputs("uv_show_end();\n", out);
            break;
        default:
            fputs("/* untyped stmt in numeric function */\n", out);
            break;
        }
    }
}

static void emit_stmts_c(FILE *out, Stmt **stmts, int n, int indent, int in_function) {
    for (int i = 0; i < n; i++) {
        Stmt *s = stmts[i];
        emit_indent(out, indent);
        switch (s->kind) {
        case S_LET:
        case S_GLOBAL:
            fprintf(out, "{ UVal _v = ");
            emit_expr(out, s->expr);
            fprintf(out, "; uv_set(\"%s\", _v); uv_release(_v); }\n", s->name);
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
            fputs("; uv_pop_scope(); return _r; }\n", out);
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
            fprintf(out, "{ UVal _it = uv_item(uv_num(_k%d), _snap%d); uv_set(\"%s\", _it); uv_release(_it); }\n",
                    id, id, s->name);
            emit_stmts_c(out, s->body, s->nbody, indent + 1, in_function);
            emit_indent(out, indent); fprintf(out, "} uv_release(_seq%d); uv_release(_snap%d); uv_release(_len%d); }\n", id, id, id);
            break;
        }
        case S_ADD:
            fprintf(out, "{ UVal _t = uv_get(\"%s\"); UVal _v = ", s->name);
            emit_expr(out, s->expr);
            fputs("; if (_t.kind == UV_TIME) { UVal _n = uv_add(_t, _v); uv_set(\"", out);
            fprintf(out, "%s\", _n); uv_release(_n); } else { uv_list_push(&_t, _v); uv_set(\"%s\", _t); } uv_release(_t); uv_release(_v); }\n",
                    s->name, s->name);
            break;
        case S_SET:
            fprintf(out, "{ UVal _t = uv_get(\"%s\"); UVal _i = ", s->name);
            emit_expr(out, s->expr);
            fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
            fprintf(out, "; uv_set_item(&_t, _i, _v); uv_set(\"%s\", _t); uv_release(_t); uv_release(_i); uv_release(_v); }\n", s->name);
            break;
        case S_SET_FIELD:
            fprintf(out, "{ UVal _t = uv_get(\"%s\"); UVal _k = ", s->name);
            emit_expr(out, s->expr);
            fputs("; UVal _v = ", out); emit_expr(out, s->expr2);
            fprintf(out, "; uv_set_field(&_t, _k, _v); uv_set(\"%s\", _t); uv_release(_t); uv_release(_k); uv_release(_v); }\n", s->name);
            break;
        case S_REMOVE:
            fprintf(out, "{ UVal _t = uv_get(\"%s\"); UVal _i = ", s->name);
            if (s->expr) emit_expr(out, s->expr); else fputs("uv_num(0)", out);
            fprintf(out, "; uv_remove_item(&_t, %d, _i); uv_set(\"%s\", _t); uv_release(_t); uv_release(_i); }\n",
                    s->flag, s->name);
            break;
        case S_REMOVE_FIELD:
            fprintf(out, "{ UVal _t = uv_get(\"%s\"); UVal _k = ", s->name);
            emit_expr(out, s->expr);
            fprintf(out, "; uv_remove_field(&_t, _k); uv_set(\"%s\", _t); uv_release(_t); uv_release(_k); }\n", s->name);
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
                fprintf(out, "uv_set(\"%s\", _m);\n", s->name);
            }
            emit_indent(out, indent + 1); fputs("uv_release(_m); }\n", out);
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
        default:
            fputs("/* skipped statement */\n", out);
            break;
        }
    }
}

static int emit_program_c(FILE *out, Stmt **program, int nprogram) {
    fputs("/* Generated by upi build. */\n", out);
    fputs("#define _GNU_SOURCE\n#include \"upi_rt.h\"\n#include <setjmp.h>\n#include <math.h>\n\n", out);
    for (int i = 0; i < nfuncs; i++) {
        Func *f = funcs[i];
        if (emit_is_number_func(f)) {
            fprintf(out, "static double %s_num(", f->name);
            for (int k = 0; k < f->arity; k++) {
                if (k) fputs(", ", out);
                fprintf(out, "double %s", f->params[k]);
            }
            fputs(");\n", out);
        }
        fprintf(out, "static UVal %s(", emit_cname(f->name));
        for (int k = 0; k < f->arity; k++) {
            if (k) fputs(", ", out);
            fprintf(out, "UVal %s", f->params[k]);
        }
        if (f->arity == 0) fputs("void", out);
        fputs(");\n", out);
    }
    fputc('\n', out);
    for (int i = 0; i < nprogram; i++) {
        Stmt *s = program[i];
        if (s->kind != S_FUNC) continue;
        Func *f = find_func(s->name);
        if (emit_is_number_func(f)) {
            fprintf(out, "static double %s_num(", s->name);
            for (int k = 0; k < s->arity; k++) {
                if (k) fputs(", ", out);
                fprintf(out, "double %s", s->params[k]);
            }
            fputs(") {\n", out);
            emit_num_stmts(out, s->body, s->nbody, 1);
            fputs("    return 0;\n}\n\n", out);
        }
        fprintf(out, "static UVal %s(", emit_cname(s->name));
        for (int k = 0; k < s->arity; k++) {
            if (k) fputs(", ", out);
            fprintf(out, "UVal %s", s->params[k]);
        }
        if (s->arity == 0) fputs("void", out);
        fputs(") {\n", out);
        if (!emit_is_number_func(f)) fputs("    uv_push_scope();\n", out);
        if (!emit_is_number_func(f)) {
            for (int k = 0; k < s->arity; k++)
                fprintf(out, "    uv_bind(\"%s\", %s);\n", s->params[k], s->params[k]);
        }
        if (emit_is_number_func(f)) {
            fputs("    return uv_from_num(", out);
            fprintf(out, "%s_num(", s->name);
            for (int k = 0; k < s->arity; k++) {
                if (k) fputs(", ", out);
                fprintf(out, "uv_as_num(%s)", s->params[k]);
            }
            fputs("));\n}\n\n", out);
        } else {
            emit_stmts_c(out, s->body, s->nbody, 1, 1);
            fputs("    uv_pop_scope();\n    return uv_num(0);\n}\n\n", out);
        }
    }
    fputs("int main(int argc, char **argv) {\n", out);
    fputs("    uv_rt_init(argc > 1 ? argc - 1 : 0, argc > 1 ? argv + 1 : argv);\n", out);
    int numeric_top = 0;
    int numeric_ok = 1;
    for (int i = 0; i < nprogram; i++) {
        Stmt *s = program[i];
        if (s->kind == S_FUNC) continue;
        if (s->kind == S_LET && !strcmp(s->type_ann, "number")) {
            numeric_top = 1;
            continue;
        }
        if (s->kind == S_WHILE) continue;
        if (s->kind == S_SHOW) {
            for (int k = 0; k < s->nexprs; k++)
                if (s->exprs[k]->kind == E_STR) numeric_ok = 0;
            continue;
        }
        numeric_ok = 0;
    }
    if (!numeric_ok) numeric_top = 0;
    if (numeric_top) {
        for (int i = 0; i < nprogram; i++) {
            Stmt *s = program[i];
            if (s->kind == S_FUNC) continue;
            if (s->kind == S_LET)
                fprintf(out, "    double %s = 0;\n", s->name);
        }
        emit_num_stmts(out, program, nprogram, 1);
    } else {
        emit_stmts_c(out, program, nprogram, 1, 0);
    }
    fputs("    uv_rt_shutdown();\n    return 0;\n}\n", out);
    return 0;
}

static int find_runtime_sources(char *rt_c, char *rt_h, char *rx_h, size_t cap) {
    const char *candidates[] = {
        "native",
        ".",
        NULL
    };
    for (int i = 0; candidates[i]; i++) {
        snprintf(rt_c, cap, "%s/upi_rt.c", candidates[i]);
        snprintf(rt_h, cap, "%s/upi_rt.h", candidates[i]);
        snprintf(rx_h, cap, "%s/upi_regex.h", candidates[i]);
        if (access(rt_c, R_OK) == 0 && access(rt_h, R_OK) == 0) return 1;
    }
    const char *home = getenv("UPI_HOME");
    if (home) {
        snprintf(rt_c, cap, "%s/native/upi_rt.c", home);
        snprintf(rt_h, cap, "%s/native/upi_rt.h", home);
        snprintf(rx_h, cap, "%s/native/upi_regex.h", home);
        if (access(rt_c, R_OK) == 0) return 1;
    }
    return 0;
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

    char cpath[] = "/tmp/upi-build-XXXXXX.c";
    /* mkstemps needs the XXXXXX before the suffix */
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

    char rt_c[1024], rt_h[1024], rx_h[1024];
    if (!find_runtime_sources(rt_c, rt_h, rx_h, sizeof(rt_c))) {
        fprintf(stderr, "error: cannot find native/upi_rt.c (run from the Upi source tree or set UPI_HOME)\n");
        unlink(cpath);
        return 1;
    }
    char cmd[4096];
    const char *cc = getenv("CC");
    if (!cc) cc = "cc";
    snprintf(cmd, sizeof(cmd),
             "%s -O2 -o '%s' '%s' '%s' -I'%s' -lm -pthread",
             cc, output, cpath, rt_c,
             !strcmp(rt_c, "native/upi_rt.c") ? "native" : ".");
    /* Include dir is the directory of the runtime sources. */
    char *slash = strrchr(rt_c, '/');
    char inc[1024];
    if (slash) {
        size_t n = (size_t)(slash - rt_c);
        memcpy(inc, rt_c, n); inc[n] = 0;
    } else strcpy(inc, ".");
    snprintf(cmd, sizeof(cmd),
             "%s -O2 -o '%s' '%s' '%s' -I'%s' -lm -pthread",
             cc, output, cpath, rt_c, inc);
    int rc = system(cmd);
    if (!getenv("UPI_KEEP_C")) unlink(cpath);
    else fprintf(stderr, "kept %s\n", cpath);
    if (rc != 0) {
        fprintf(stderr, "error: C compiler failed while building '%s'\n", output);
        return 1;
    }
    return 0;
#endif
}
