/* YAML (libyaml, YAML 1.2 core schema) -> JSON and JSON -> YAML (block style). */
#include "data_internal.h"
#include <yaml.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifndef strcasecmp
#define strcasecmp _stricmp
#endif

/* ------------------------------------------------------------ scalar rules */
static int is_digit(char c) { return c >= '0' && c <= '9'; }

static yyjson_mut_val *resolve_plain(yyjson_mut_doc *d, const char *s, size_t n) {
    char tmp[64]; size_t i;
    if (n == 0 || !strcmp(s, "~") || !strcmp(s, "null") || !strcmp(s, "Null") || !strcmp(s, "NULL")) return yyjson_mut_null(d);
    if (!strcmp(s, "true") || !strcmp(s, "True") || !strcmp(s, "TRUE")) return yyjson_mut_bool(d, 1);
    if (!strcmp(s, "false") || !strcmp(s, "False") || !strcmp(s, "FALSE")) return yyjson_mut_bool(d, 0);
    if (n < sizeof tmp) {
        if (n > 2 && s[0] == '0' && s[1] == 'o') {
            for (i = 2; i < n; i++) if (s[i] < '0' || s[i] > '7') goto notint;
            if (n - 2 <= 21) return yyjson_mut_uint(d, _strtoui64(s + 2, NULL, 8));
        }
        if (n > 2 && s[0] == '0' && s[1] == 'x') {
            for (i = 2; i < n; i++) if (!isxdigit((unsigned char)s[i])) goto notint;
            if (n - 2 <= 15) return yyjson_mut_uint(d, _strtoui64(s + 2, NULL, 16));
        }
    notint:;
    }
    {
        const char *p = s; int digits = 0, frac = 0, ex = 0;
        if (*p == '-' || *p == '+') p++;
        while (is_digit(*p)) { p++; digits++; }
        if (digits && *p == 0) {
            if (digits <= 18) return yyjson_mut_sint(d, _strtoi64(s, NULL, 10));
            return yyjson_mut_real(d, strtod(s, NULL));
        }
        if (*p == '.') { p++; while (is_digit(*p)) { p++; frac++; } }
        if (digits || frac) {
            if (*p == 'e' || *p == 'E') {
                p++; if (*p == '-' || *p == '+') p++;
                if (is_digit(*p)) { while (is_digit(*p)) p++; ex = 1; } else return yyjson_mut_strncpy(d, s, n);
            }
            (void)ex;
            if (*p == 0 && (digits || frac)) return yyjson_mut_real(d, strtod(s, NULL));
        }
    }
    return yyjson_mut_strncpy(d, s, n);
}

/* --------------------------------------------------------------- builder */
typedef struct { char *name; yyjson_mut_val *val; uint32_t nodes; } anchor_t;
typedef struct {
    int is_map;
    yyjson_mut_val *cont;
    yyjson_mut_val *key;       /* pending key (strings in doc) */
    int key_is_merge;
    yyjson_mut_val **merges; size_t nmerges, capmerges;
    char *anchor; uint32_t nodes_start;
} frame_t;

typedef struct {
    yyjson_mut_doc *d;
    frame_t *st; size_t nst, capst;
    anchor_t *an; size_t nan, capan;
    uint32_t nodes;
    yyjson_mut_val *roots[1]; /* unused */
} build_t;

static void anchor_set(build_t *b, const char *name, yyjson_mut_val *v, uint32_t nodes) {
    size_t i;
    for (i = 0; i < b->nan; i++) if (!strcmp(b->an[i].name, name)) { b->an[i].val = v; b->an[i].nodes = nodes; return; }
    if (b->nan == b->capan) {
        size_t nc = b->capan ? b->capan * 2 : 16; anchor_t *p = (anchor_t *)realloc(b->an, nc * sizeof *p);
        if (!p) return;
        b->an = p; b->capan = nc;
    }
    b->an[b->nan].name = _strdup(name); b->an[b->nan].val = v; b->an[b->nan].nodes = nodes; b->nan++;
}

static yyjson_mut_val *key_from(build_t *b, yyjson_mut_val *v) {
    if (yyjson_mut_is_str(v)) return v;
    {
        char *s = yyjson_mut_val_write(v, 0, NULL); yyjson_mut_val *k;
        if (!s) return NULL;
        k = yyjson_mut_strcpy(b->d, s);
        free(s);
        return k;
    }
}

/* attach a finished node to its parent. Returns 0 on failure. */
static int attach(build_t *b, yyjson_mut_val *v, int plain_merge_key_candidate, const char *plain_text) {
    frame_t *f;
    if (b->nst == 0) return 1;
    f = &b->st[b->nst - 1];
    if (!f->is_map) return yyjson_mut_arr_add_val(f->cont, v);
    if (!f->key) {
        f->key = key_from(b, v);
        f->key_is_merge = plain_merge_key_candidate && plain_text && !strcmp(plain_text, "<<");
        return f->key != NULL;
    }
    if (f->key_is_merge) {
        if (f->nmerges == f->capmerges) {
            size_t nc = f->capmerges ? f->capmerges * 2 : 4; yyjson_mut_val **p = (yyjson_mut_val **)realloc(f->merges, nc * sizeof *p);
            if (!p) return 0;
            f->merges = p; f->capmerges = nc;
        }
        f->merges[f->nmerges++] = v;
    } else if (!yyjson_mut_obj_add(f->cont, f->key, v)) return 0;
    f->key = NULL; f->key_is_merge = 0;
    return 1;
}

static void merge_into(build_t *b, yyjson_mut_val *cont, yyjson_mut_val *src) {
    size_t i, max; yyjson_mut_val *k, *v;
    if (yyjson_mut_is_obj(src)) {
        yyjson_mut_obj_foreach(src, i, max, k, v) {
            if (!yyjson_mut_obj_getn(cont, yyjson_mut_get_str(k), yyjson_mut_get_len(k)))
                yyjson_mut_obj_add(cont, yyjson_mut_strncpy(b->d, yyjson_mut_get_str(k), yyjson_mut_get_len(k)), yyjson_mut_val_mut_copy(b->d, v));
        }
    } else if (yyjson_mut_is_arr(src)) {
        yyjson_mut_val *it;
        yyjson_mut_arr_foreach(src, i, max, it) if (yyjson_mut_is_obj(it)) merge_into(b, cont, it);
    }
}

static void build_free(build_t *b) {
    size_t i;
    for (i = 0; i < b->nst; i++) { free(b->st[i].merges); free(b->st[i].anchor); }
    for (i = 0; i < b->nan; i++) free(b->an[i].name);
    free(b->st); free(b->an);
}

cv_code cv_yaml_to_json_file(const char *utf8, size_t n, const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err) {
    yaml_parser_t p; yaml_event_t ev; build_t b; cv_code rc = CV_OK; int done = 0;
    yyjson_mut_val *roots[1]; yyjson_mut_val **docs = NULL; size_t ndocs = 0, capdocs = 0;
    yyjson_mut_val *cur_root = NULL;
    memset(&b, 0, sizeof b); (void)roots;
    b.d = yyjson_mut_doc_new(NULL);
    if (!b.d) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    if (!yaml_parser_initialize(&p)) { yyjson_mut_doc_free(b.d); return cv_fail(err, CV_E_INTERNAL, "libyaml init failed"); }
    yaml_parser_set_input_string(&p, (const unsigned char *)utf8, n);
    while (!done) {
        yyjson_mut_val *v = NULL; int ok = 1;
        if (cv_cancelled(ctx)) { rc = cv_fail(err, CV_E_CANCELLED, "cancelled"); break; }
        if (!yaml_parser_parse(&p, &ev)) {
            rc = cv_fail(err, CV_E_DECODE_FAILED, "invalid YAML at line %u: %s", (unsigned)p.problem_mark.line + 1, p.problem ? p.problem : "error");
            break;
        }
        switch (ev.type) {
        case YAML_STREAM_END_EVENT: done = 1; break;
        case YAML_DOCUMENT_START_EVENT: cur_root = NULL; break;
        case YAML_DOCUMENT_END_EVENT:
            if (ndocs == capdocs) {
                size_t nc = capdocs ? capdocs * 2 : 4; yyjson_mut_val **np = (yyjson_mut_val **)realloc(docs, nc * sizeof *np);
                if (!np) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); done = 1; break; }
                docs = np; capdocs = nc;
            }
            docs[ndocs++] = cur_root ? cur_root : yyjson_mut_null(b.d);
            break;
        case YAML_SCALAR_EVENT: {
            const char *val = (const char *)ev.data.scalar.value; size_t len = ev.data.scalar.length;
            const char *tag = (const char *)ev.data.scalar.tag; int plain = ev.data.scalar.style == YAML_PLAIN_SCALAR_STYLE;
            if (++b.nodes > CV_MAX_YAML_NODES) { rc = cv_fail(err, CV_E_LIMIT_EXCEEDED, "YAML node limit exceeded"); done = 1; break; }
            if (tag && !strcmp(tag, "tag:yaml.org,2002:str")) v = yyjson_mut_strncpy(b.d, val, len);
            else if (plain || (tag && (!strcmp(tag, "tag:yaml.org,2002:int") || !strcmp(tag, "tag:yaml.org,2002:float") ||
                                       !strcmp(tag, "tag:yaml.org,2002:bool") || !strcmp(tag, "tag:yaml.org,2002:null")))) {
                v = resolve_plain(b.d, val, len);
            } else v = yyjson_mut_strncpy(b.d, val, len);
            if (!v) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); done = 1; break; }
            if (ev.data.scalar.anchor) anchor_set(&b, (const char *)ev.data.scalar.anchor, v, 1);
            if (b.nst == 0) cur_root = v;
            else ok = attach(&b, v, plain && !tag, val);
            break;
        }
        case YAML_ALIAS_EVENT: {
            size_t i; const char *nm = (const char *)ev.data.alias.anchor; anchor_t *a = NULL;
            for (i = 0; i < b.nan; i++) if (!strcmp(b.an[i].name, nm)) a = &b.an[i];
            if (!a) { rc = cv_fail(err, CV_E_DECODE_FAILED, "undefined YAML alias"); done = 1; break; }
            if ((uint64_t)b.nodes + a->nodes > CV_MAX_YAML_NODES) { rc = cv_fail(err, CV_E_LIMIT_EXCEEDED, "YAML alias expansion exceeds the node limit"); done = 1; break; }
            b.nodes += a->nodes;
            v = yyjson_mut_val_mut_copy(b.d, a->val);
            if (!v) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); done = 1; break; }
            if (b.nst == 0) cur_root = v; else ok = attach(&b, v, 0, NULL);
            break;
        }
        case YAML_MAPPING_START_EVENT:
        case YAML_SEQUENCE_START_EVENT: {
            int is_map = ev.type == YAML_MAPPING_START_EVENT; frame_t *f; const char *anc = is_map ? (const char *)ev.data.mapping_start.anchor : (const char *)ev.data.sequence_start.anchor;
            if (++b.nodes > CV_MAX_YAML_NODES) { rc = cv_fail(err, CV_E_LIMIT_EXCEEDED, "YAML node limit exceeded"); done = 1; break; }
            if ((int)b.nst >= CV_MAX_NESTING) { rc = cv_fail(err, CV_E_LIMIT_EXCEEDED, "YAML nesting exceeds %d levels", CV_MAX_NESTING); done = 1; break; }
            if (b.nst == b.capst) {
                size_t nc = b.capst ? b.capst * 2 : 16; frame_t *np = (frame_t *)realloc(b.st, nc * sizeof *np);
                if (!np) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); done = 1; break; }
                b.st = np; b.capst = nc;
            }
            f = &b.st[b.nst++]; memset(f, 0, sizeof *f);
            f->is_map = is_map; f->cont = is_map ? yyjson_mut_obj(b.d) : yyjson_mut_arr(b.d);
            f->anchor = anc ? _strdup(anc) : NULL; f->nodes_start = b.nodes - 1;
            break;
        }
        case YAML_MAPPING_END_EVENT:
        case YAML_SEQUENCE_END_EVENT: {
            frame_t *f = &b.st[b.nst - 1]; yyjson_mut_val *c = f->cont; size_t i;
            for (i = 0; i < f->nmerges; i++) merge_into(&b, c, f->merges[i]);
            if (f->anchor) anchor_set(&b, f->anchor, c, b.nodes - f->nodes_start);
            free(f->merges); free(f->anchor);
            b.nst--;
            if (b.nst == 0) cur_root = c; else ok = attach(&b, c, 0, NULL);
            break;
        }
        default: break;
        }
        yaml_event_delete(&ev);
        if (!ok && rc == CV_OK) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); }
        if (rc != CV_OK) break;
    }
    yaml_parser_delete(&p);
    if (rc == CV_OK) {
        yyjson_mut_val *root;
        if (ndocs == 0) root = yyjson_mut_null(b.d);
        else if (ndocs == 1) root = docs[0];
        else {
            size_t i; root = yyjson_mut_arr(b.d);
            for (i = 0; i < ndocs; i++) yyjson_mut_arr_add_val(root, docs[i]);
            if (ctx) cv_warn(&ctx->warn, "multi_document");
        }
        yyjson_mut_doc_set_root(b.d, root);
        rc = cv_json_write_file(b.d, o->data.json_indent, tmp_w, err);
    }
    free(docs);
    build_free(&b);
    yyjson_mut_doc_free(b.d);
    return rc;
}

/* ------------------------------------------------------------ JSON -> YAML */
typedef struct { char *p; size_t n, cap; int fail; } ysb;
static void yput(ysb *b, const char *s, size_t n) {
    if (b->fail) return;
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 1024; char *np;
        while (nc < b->n + n + 1) nc *= 2;
        np = (char *)realloc(b->p, nc);
        if (!np) { b->fail = 1; return; }
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void ys(ysb *b, const char *s) { yput(b, s, strlen(s)); }
static void yind(ysb *b, int n) { while (n-- > 0) yput(b, " ", 1); }

static int needs_quote(const char *s, size_t len) {
    static const char *words[] = {"true", "false", "yes", "no", "on", "off", "y", "n", "null", "~", NULL};
    size_t i; int k;
    if (len == 0) return 1;
    if (s[0] == ' ' || s[len - 1] == ' ' || s[0] == '\t' || s[len - 1] == '\t') return 1;
    if (strchr("-?:,[]{}#&*!|>'\"%@`", s[0])) return 1;
    if (is_digit(s[0]) || s[0] == '.' || s[0] == '+') return 1;
    for (k = 0; words[k]; k++) if (!strcasecmp(s, words[k])) return 1;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F) return 1;
        if (c == ':' && (i + 1 == len || s[i + 1] == ' ')) return 1;
        if (c == '#' && i > 0 && s[i - 1] == ' ') return 1;
        if (c == 0xC2 && i + 1 < len && (unsigned char)s[i + 1] == 0x85) return 1;
        if (c == 0xEF && i + 2 < len && (unsigned char)s[i + 1] == 0xBB && (unsigned char)s[i + 2] == 0xBF) return 1;
    }
    return 0;
}

static void ystr(ysb *b, const char *s, size_t len) {
    size_t i;
    if (!needs_quote(s, len)) { yput(b, s, len); return; }
    yput(b, "\"", 1);
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i]; char t[8];
        switch (c) {
        case '"': ys(b, "\\\""); break;
        case '\\': ys(b, "\\\\"); break;
        case '\n': ys(b, "\\n"); break;
        case '\r': ys(b, "\\r"); break;
        case '\t': ys(b, "\\t"); break;
        default:
            if (c < 0x20 || c == 0x7F) { _snprintf(t, sizeof t, "\\x%02X", c); ys(b, t); }
            else yput(b, (const char *)&c, 1);
        }
    }
    yput(b, "\"", 1);
}

static int is_container(yyjson_val *v) { return yyjson_is_obj(v) ? yyjson_obj_size(v) > 0 : (yyjson_is_arr(v) ? yyjson_arr_size(v) > 0 : 0); }

static void yscalar(ysb *b, yyjson_val *v) {
    if (yyjson_is_null(v)) ys(b, "null");
    else if (yyjson_is_bool(v)) ys(b, yyjson_get_bool(v) ? "true" : "false");
    else if (yyjson_is_str(v)) ystr(b, yyjson_get_str(v), yyjson_get_len(v));
    else if (yyjson_is_num(v)) { char *t = yyjson_val_write(v, 0, NULL); if (t) { ys(b, t); free(t); } else b->fail = 1; }
    else if (yyjson_is_obj(v)) ys(b, "{}");
    else ys(b, "[]");
}

static void yemit(ysb *b, yyjson_val *v, int indent, int inline_first) {
    size_t i, max; int first = 1;
    if (yyjson_is_obj(v) && yyjson_obj_size(v)) {
        yyjson_val *k, *val;
        yyjson_obj_foreach(v, i, max, k, val) {
            if (!(first && inline_first)) yind(b, indent);
            first = 0;
            ystr(b, yyjson_get_str(k), yyjson_get_len(k));
            ys(b, ":");
            if (is_container(val)) { ys(b, "\n"); yemit(b, val, indent + 2, 0); }
            else { ys(b, " "); yscalar(b, val); ys(b, "\n"); }
        }
    } else if (yyjson_is_arr(v) && yyjson_arr_size(v)) {
        yyjson_val *it;
        yyjson_arr_foreach(v, i, max, it) {
            if (!(first && inline_first)) yind(b, indent);
            first = 0;
            ys(b, "-");
            if (is_container(it)) { ys(b, " "); yemit(b, it, indent + 2, 1); }
            else { ys(b, " "); yscalar(b, it); ys(b, "\n"); }
        }
    }
}

cv_code cv_json_to_yaml_file(yyjson_val *root, const wchar_t *tmp_w, cv_error *err) {
    ysb b; cv_code rc;
    memset(&b, 0, sizeof b);
    if (is_container(root)) yemit(&b, root, 0, 0);
    else { yscalar(&b, root); ys(&b, "\n"); }
    if (b.fail) { free(b.p); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
    rc = cv_write_file_w(tmp_w, b.p ? b.p : "", b.n, err);
    free(b.p);
    return rc;
}
