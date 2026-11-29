/* CSV / JSON / XLSX conversions (YAML lives in yaml_json.c). */
#include "data_internal.h"
#include <xlsxwriter.h>
#include <xlsxio_read.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ------------------------------------------------------------------ arena */
void *cv_arena_alloc(cv_arena *a, size_t n) {
    arena_chunk *c = a->head; void *p;
    n = (n + 7) & ~(size_t)7;
    if (!c || c->cap - c->used < n) {
        size_t cap = n > (1u << 20) ? n : (1u << 20);
        c = (arena_chunk *)malloc(sizeof *c + cap);
        if (!c) return NULL;
        c->next = a->head; c->used = 0; c->cap = cap; a->head = c;
    }
    p = (char *)(c + 1) + c->used;
    c->used += n;
    return p;
}
char *cv_arena_strndup(cv_arena *a, const char *s, size_t n) {
    char *p = (char *)cv_arena_alloc(a, n + 1);
    if (!p) return NULL;
    memcpy(p, s, n); p[n] = 0;
    return p;
}
void cv_arena_free(cv_arena *a) {
    arena_chunk *c = a->head;
    while (c) { arena_chunk *n = c->next; free(c); c = n; }
    a->head = NULL;
}
void cv_table_free(cv_table *t) {
    free(t->rows); free(t->header);
    cv_arena_free(&t->arena);
    memset(t, 0, sizeof *t);
}

typedef struct { char *p; size_t n, cap; } sb_t;
static int sb_put(sb_t *b, const void *d, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 256; char *np;
        while (nc < b->n + n + 1) nc *= 2;
        np = (char *)realloc(b->p, nc);
        if (!np) return 0;
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, d, n); b->n += n; b->p[b->n] = 0;
    return 1;
}
static int sb_c(sb_t *b, char c) { return sb_put(b, &c, 1); }

static cv_row *table_add_row(cv_table *t, size_t ncells) {
    cv_row *r;
    if (t->nrows == t->caprows) {
        size_t nc = t->caprows ? t->caprows * 2 : 64; cv_row *p = (cv_row *)realloc(t->rows, nc * sizeof *p);
        if (!p) return NULL;
        t->rows = p; t->caprows = nc;
    }
    r = &t->rows[t->nrows];
    r->n = ncells;
    r->cells = ncells ? (cv_cell *)cv_arena_alloc(&t->arena, ncells * sizeof(cv_cell)) : NULL;
    if (ncells && !r->cells) return NULL;
    if (ncells) memset(r->cells, 0, ncells * sizeof(cv_cell));
    t->nrows++;
    return r;
}

/* ------------------------------------------------------------ number rules */
int cv_infer_number(const char *s, double *d, int64_t *iv, int *is_int) {
    const char *p = s; int digits = 0, lead = 1, frac = 0, ex = 0;
    if (*p == '-') p++;
    if (*p == '0') { p++; digits = 1; lead = 0; if (*p >= '0' && *p <= '9') return 0; }
    else if (*p >= '1' && *p <= '9') { while (*p >= '0' && *p <= '9') { p++; digits++; } }
    else return 0;
    (void)lead;
    if (*p == '.') {
        const char *q = ++p;
        if (!(*q >= '0' && *q <= '9')) return 0;
        while (*p >= '0' && *p <= '9') { p++; digits++; }
        frac = 1;
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        if (!(*p >= '0' && *p <= '9')) return 0;
        while (*p >= '0' && *p <= '9') p++;
        ex = 1;
    }
    if (*p) return 0;
    if (digits > 15) return 0;
    *is_int = !frac && !ex;
    if (*is_int) *iv = _strtoi64(s, NULL, 10);
    *d = strtod(s, NULL);
    return 1;
}

/* resolve the effective type of a cell for the sinks */
static int cell_type(const cv_cell *c, int infer, double *d, int64_t *iv, int *is_int) {
    if (c->type != CELL_RAW) return c->type;
    if (!c->s || !c->s[0]) return infer ? CELL_NULL : CELL_STR;
    if (!infer) return CELL_STR;
    if (cv_infer_number(c->s, d, iv, is_int)) return CELL_NUM;
    if (!strcmp(c->s, "true") || !strcmp(c->s, "false")) return CELL_BOOL;
    return CELL_STR;
}

/* ------------------------------------------------------------------- CSV */
static int detect_delim(const char *s, size_t n) {
    static const char cand[] = {',', ';', '\t', '|'};
    int counts[4][20]; int nlines = 0, ci; size_t i = 0;
    int bestscore = 0, bestcount = 0, best = ',';
    memset(counts, 0, sizeof counts);
    while (i < n && nlines < 20) {
        int inq = 0, any = 0; int cnt[4] = {0, 0, 0, 0};
        for (; i < n; i++) {
            char c = s[i];
            if (c == '"') { inq = !inq; any = 1; continue; }
            if (!inq && (c == '\n' || c == '\r')) { while (i < n && (s[i] == '\n' || s[i] == '\r')) i++; break; }
            any = 1;
            if (!inq) for (ci = 0; ci < 4; ci++) if (c == cand[ci]) cnt[ci]++;
        }
        if (any) { for (ci = 0; ci < 4; ci++) counts[ci][nlines] = cnt[ci]; nlines++; }
    }
    if (!nlines) return ',';
    for (ci = 0; ci < 4; ci++) {
        int k, bestc = 0, bestn = 0;
        for (k = 0; k < nlines; k++) {
            int m, same = 0;
            for (m = 0; m < nlines; m++) if (counts[ci][m] == counts[ci][k]) same++;
            if (same > bestn || (same == bestn && counts[ci][k] > bestc)) { bestn = same; bestc = counts[ci][k]; }
        }
        if (bestc > 0 && (bestn > bestscore || (bestn == bestscore && bestc > bestcount))) { bestscore = bestn; bestcount = bestc; best = cand[ci]; }
    }
    return best;
}

static cv_code csv_parse(const char *s, size_t n, int delim, cv_table *t, cv_ctx *ctx, cv_error *err) {
    sb_t f = {0}; size_t i = 0; cv_cell *tmp = NULL; size_t tn = 0, tcap = 0; int quoted_field = 0; cv_code rc = CV_OK;
    int inq = 0, have = 0;
    for (i = 0; i <= n; i++) {
        int eof = (i == n); char c = eof ? 0 : s[i];
        if (!eof && inq) {
            if (c == '"') { if (i + 1 < n && s[i + 1] == '"') { sb_c(&f, '"'); i++; } else inq = 0; }
            else sb_c(&f, c);
            continue;
        }
        if (!eof && c == '"' && f.n == 0 && !quoted_field) { inq = 1; quoted_field = 1; have = 1; continue; }
        if (!eof && c == delim) goto end_field;
        if (eof || c == '\n' || c == '\r') {
            if (!eof && c == '\r' && i + 1 < n && s[i + 1] == '\n') i++;
            if (eof && !have && f.n == 0 && tn == 0) break;
            goto end_field_row;
        }
        have = 1;
        sb_c(&f, c);
        continue;
    end_field_row:
        /* a completely empty line is skipped */
        if (tn == 0 && f.n == 0 && !quoted_field && !have) continue;
    end_field:
        if (tn == tcap) {
            size_t nc = tcap ? tcap * 2 : 32; cv_cell *np = (cv_cell *)realloc(tmp, nc * sizeof *np);
            if (!np) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
            tmp = np; tcap = nc;
        }
        tmp[tn].s = cv_arena_strndup(&t->arena, f.p ? f.p : "", f.n);
        tmp[tn].type = CELL_RAW;
        if (!tmp[tn].s) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
        tn++; f.n = 0; if (f.p) f.p[0] = 0; quoted_field = 0; have = 1;
        if (eof || c == '\n' || c == '\r') {
            cv_row *r = table_add_row(t, tn);
            if (!r) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
            memcpy(r->cells, tmp, tn * sizeof(cv_cell));
            tn = 0; have = 0;
            if ((t->nrows & 0xFFFF) == 0 && cv_cancelled(ctx)) { rc = cv_fail(err, CV_E_CANCELLED, "cancelled"); goto fail; }
        }
        if (eof) break;
    }
fail:
    free(f.p); free(tmp);
    return rc;
}

static cv_code csv_write(const cv_table *t, int delim, int bom, int with_header, cv_ctx *ctx, const wchar_t *tmp_w, cv_error *err) {
    sb_t b = {0}; size_t r, c; cv_code rc = CV_OK;
    if (bom) sb_put(&b, "\xEF\xBB\xBF", 3);
    if (with_header && t->header) {
        for (c = 0; c < t->nheader; c++) {
            const char *s = t->header[c]; int q = strpbrk(s, "\"\r\n") || strchr(s, delim);
            if (c) sb_c(&b, (char)delim);
            if (q) { const char *p; sb_c(&b, '"'); for (p = s; *p; p++) { if (*p == '"') sb_c(&b, '"'); sb_c(&b, *p); } sb_c(&b, '"'); }
            else sb_put(&b, s, strlen(s));
        }
        sb_put(&b, "\r\n", 2);
    }
    for (r = 0; r < t->nrows; r++) {
        for (c = 0; c < t->rows[r].n; c++) {
            const cv_cell *cl = &t->rows[r].cells[c]; const char *s = cl->s ? cl->s : "";
            int q = strpbrk(s, "\"\r\n") != NULL || strchr(s, delim) != NULL;
            if (cl->type == CELL_NULL) s = "";
            if (c) sb_c(&b, (char)delim);
            if (q) { const char *p; sb_c(&b, '"'); for (p = s; *p; p++) { if (*p == '"') sb_c(&b, '"'); sb_c(&b, *p); } sb_c(&b, '"'); }
            else sb_put(&b, s, strlen(s));
        }
        sb_put(&b, "\r\n", 2);
        if ((r & 0xFFFF) == 0xFFFF && cv_cancelled(ctx)) { free(b.p); return cv_fail(err, CV_E_CANCELLED, "cancelled"); }
    }
    if (!b.p) { sb_put(&b, "", 0); }
    if (!b.p) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    rc = cv_write_file_w(tmp_w, b.p, b.n, err);
    free(b.p);
    return rc;
}

/* -------------------------------------------------------------- JSON <-> table */
cv_code cv_json_depth_check(const char *s, size_t n, cv_error *err) {
    size_t i; int depth = 0, instr = 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (instr) { if (c == '\\') i++; else if (c == '"') instr = 0; continue; }
        if (c == '"') instr = 1;
        else if (c == '[' || c == '{') { if (++depth > CV_MAX_NESTING) return cv_fail(err, CV_E_LIMIT_EXCEEDED, "JSON nesting exceeds %d levels", CV_MAX_NESTING); }
        else if (c == ']' || c == '}') depth--;
    }
    return CV_OK;
}

cv_code cv_json_write_file(yyjson_mut_doc *doc, int indent, const wchar_t *tmp_w, cv_error *err) {
    yyjson_write_flag fl = indent == 0 ? 0 : (indent == 2 ? YYJSON_WRITE_PRETTY_TWO_SPACES : YYJSON_WRITE_PRETTY);
    yyjson_write_err we; size_t len = 0; char *s; cv_code rc; char *s2;
    s = yyjson_mut_write_opts(doc, fl, NULL, &len, &we);
    if (!s) return cv_fail(err, CV_E_ENCODE_FAILED, "JSON serialisation failed: %s", we.msg ? we.msg : "error");
    s2 = (char *)realloc(s, len + 2);
    if (!s2) { free(s); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
    s2[len] = '\n';
    rc = cv_write_file_w(tmp_w, s2, len + 1, err);
    free(s2);
    return rc;
}

static uint32_t fnv(const char *s) { uint32_t h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }

static cv_code cell_from_json(cv_table *t, cv_cell *c, yyjson_val *v, cv_error *err) {
    char *tmp;
    switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_NULL: c->type = CELL_NULL; c->s = ""; break;
    case YYJSON_TYPE_BOOL: c->type = CELL_BOOL; c->s = yyjson_get_bool(v) ? "true" : "false"; break;
    case YYJSON_TYPE_STR: c->type = CELL_STR; c->s = cv_arena_strndup(&t->arena, yyjson_get_str(v), yyjson_get_len(v)); break;
    case YYJSON_TYPE_NUM:
        tmp = yyjson_val_write(v, 0, NULL);
        if (!tmp) return cv_fail(err, CV_E_INTERNAL, "out of memory");
        c->type = CELL_NUM; c->s = cv_arena_strndup(&t->arena, tmp, strlen(tmp)); free(tmp); break;
    default:
        tmp = yyjson_val_write(v, 0, NULL);
        if (!tmp) return cv_fail(err, CV_E_INTERNAL, "out of memory");
        c->type = CELL_STR; c->s = cv_arena_strndup(&t->arena, tmp, strlen(tmp)); free(tmp); break;
    }
    return c->s ? CV_OK : cv_fail(err, CV_E_INTERNAL, "out of memory");
}

static cv_code json_to_table(yyjson_val *root, cv_table *t, cv_error *err) {
    size_t i, max; yyjson_val *el; int mode = 0; /* 1 objects, 2 arrays */
    int32_t *ht = NULL; size_t hsz = 1u << 18, ncols = 0, kcap = 0; char **keys = NULL; cv_code rc = CV_OK;
    if (!yyjson_is_arr(root)) return cv_fail(err, CV_E_UNSUPPORTED_STRUCTURE, "top level must be an array of objects or arrays");
    yyjson_arr_foreach(root, i, max, el) {
        int m = yyjson_is_obj(el) ? 1 : (yyjson_is_arr(el) ? 2 : 0);
        if (!m || (mode && m != mode)) return cv_fail(err, CV_E_UNSUPPORTED_STRUCTURE, "array elements must all be objects or all be arrays");
        mode = m;
    }
    if (mode == 2) {
        yyjson_arr_foreach(root, i, max, el) {
            size_t j, mj; yyjson_val *v; cv_row *r = table_add_row(t, yyjson_arr_size(el));
            if (!r) return cv_fail(err, CV_E_INTERNAL, "out of memory");
            yyjson_arr_foreach(el, j, mj, v) if ((rc = cell_from_json(t, &r->cells[j], v, err)) != CV_OK) return rc;
        }
        return CV_OK;
    }
    if (mode == 0) return CV_OK; /* empty array */
    ht = (int32_t *)malloc(hsz * sizeof(int32_t));
    if (!ht) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    memset(ht, 0xFF, hsz * sizeof(int32_t));
    yyjson_arr_foreach(root, i, max, el) {
        size_t j, mj; yyjson_val *k, *v;
        yyjson_obj_foreach(el, j, mj, k, v) {
            const char *ks = yyjson_get_str(k); uint32_t h = fnv(ks) & (uint32_t)(hsz - 1);
            (void)v;
            while (ht[h] >= 0 && strcmp(keys[ht[h]], ks)) h = (h + 1) & (uint32_t)(hsz - 1);
            if (ht[h] < 0) {
                if (ncols >= 100000) { rc = cv_fail(err, CV_E_LIMIT_EXCEEDED, "too many columns"); goto out; }
                if (ncols == kcap) {
                    size_t nc = kcap ? kcap * 2 : 64; char **nk = (char **)realloc(keys, nc * sizeof(char *));
                    if (!nk) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto out; }
                    keys = nk; kcap = nc;
                }
                keys[ncols] = cv_arena_strndup(&t->arena, ks, yyjson_get_len(k));
                ht[h] = (int32_t)ncols++;
            }
        }
    }
    if ((uint64_t)ncols * yyjson_arr_size(root) > 64000000ull) { rc = cv_fail(err, CV_E_LIMIT_EXCEEDED, "table too large"); goto out; }
    t->header = keys; t->nheader = ncols; keys = NULL; /* ownership moves to the table */
    t->has_header = 1;
    yyjson_arr_foreach(root, i, max, el) {
        size_t j, mj; yyjson_val *k, *v; cv_row *r = table_add_row(t, ncols);
        if (!r) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto out; }
        for (j = 0; j < ncols; j++) { r->cells[j].type = CELL_NULL; r->cells[j].s = ""; }
        yyjson_obj_foreach(el, j, mj, k, v) {
            const char *ks = yyjson_get_str(k); uint32_t h = fnv(ks) & (uint32_t)(hsz - 1);
            while (ht[h] >= 0 && strcmp(t->header[ht[h]], ks)) h = (h + 1) & (uint32_t)(hsz - 1);
            if (ht[h] >= 0 && (rc = cell_from_json(t, &r->cells[ht[h]], v, err)) != CV_OK) goto out;
        }
    }
out:
    free(ht); free(keys);
    return rc;
}

/* table -> JSON document (csv / xlsx sources) */
static yyjson_mut_val *cell_to_json(yyjson_mut_doc *d, const cv_cell *c, int infer) {
    double dv = 0; int64_t iv = 0; int is_int = 0; int ty = cell_type(c, infer, &dv, &iv, &is_int);
    switch (ty) {
    case CELL_NULL: return yyjson_mut_null(d);
    case CELL_NUM: return is_int ? yyjson_mut_sint(d, iv) : yyjson_mut_real(d, dv);
    case CELL_BOOL: return yyjson_mut_bool(d, !strcmp(c->s, "true"));
    default: return yyjson_mut_strcpy(d, c->s ? c->s : "");
    }
}

static cv_code table_to_json_file(const cv_table *t, const cv_data_opts *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *root, *row; size_t r, c; cv_code rc;
    char **names = NULL; size_t nnames = 0;
    if (!d) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    root = yyjson_mut_arr(d); yyjson_mut_doc_set_root(d, root);
    r = 0;
    if (o->header && t->nrows > 0) {
        /* header row => unique, non-empty key names */
        const cv_row *h = &t->rows[0]; nnames = h->n;
        names = (char **)calloc(nnames ? nnames : 1, sizeof(char *));
        for (c = 0; c < nnames; c++) {
            const char *s = h->cells[c].s ? h->cells[c].s : ""; size_t k; int dup = (*s == 0);
            for (k = 0; k < c && !dup; k++) if (!strcmp(names[k], s)) dup = 1;
            if (dup) { char tmp[32]; _snprintf(tmp, sizeof tmp, "col_%u", (unsigned)(c + 1)); names[c] = _strdup(tmp); }
            else names[c] = _strdup(s);
        }
        r = 1;
    }
    for (; r < t->nrows; r++) {
        const cv_row *rw = &t->rows[r];
        if (o->header) {
            row = yyjson_mut_obj(d);
            for (c = 0; c < rw->n || c < nnames; c++) {
                const char *key; char tmp[32]; yyjson_mut_val *v; cv_cell empty = {"", CELL_RAW};
                if (c < nnames) key = names[c]; else { _snprintf(tmp, sizeof tmp, "col_%u", (unsigned)(c + 1)); key = tmp; }
                v = cell_to_json(d, c < rw->n ? &rw->cells[c] : &empty, o->infer_types);
                yyjson_mut_obj_add(row, yyjson_mut_strcpy(d, key), v);
            }
        } else {
            row = yyjson_mut_arr(d);
            for (c = 0; c < rw->n; c++) yyjson_mut_arr_add_val(row, cell_to_json(d, &rw->cells[c], o->infer_types));
        }
        yyjson_mut_arr_add_val(root, row);
        if ((r & 0x3FFF) == 0 && cv_cancelled(ctx)) { rc = cv_fail(err, CV_E_CANCELLED, "cancelled"); goto out; }
    }
    rc = cv_json_write_file(d, o->json_indent, tmp_w, err);
out:
    if (names) { for (c = 0; c < nnames; c++) free(names[c]); free(names); }
    yyjson_mut_doc_free(d);
    return rc;
}

/* --------------------------------------------------------------- XLSX */
static cv_code xlsx_write_at(const cv_table *t, int infer, int bold_header, const char *path8, cv_error *err) {
    char *u8 = _strdup(path8);
    lxw_workbook *wb; lxw_worksheet *ws; lxw_format *bold; size_t r, c, row = 0; int hdr = (t->header != NULL);
    size_t total_rows = t->nrows + (hdr ? 1 : 0), maxc = t->nheader;
    lxw_error le; (void)bold_header;
    for (r = 0; r < t->nrows; r++) if (t->rows[r].n > maxc) maxc = t->rows[r].n;
    if (total_rows > CV_XLSX_MAX_ROWS || maxc > CV_XLSX_MAX_COLS) { free(u8); return cv_fail(err, CV_E_LIMIT_EXCEEDED, "spreadsheet exceeds Excel limits (1048576 rows x 16384 columns)"); }
    if (!u8) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    wb = workbook_new(u8);
    free(u8);
    if (!wb) return cv_fail(err, CV_E_IO_ERROR, "cannot create XLSX file");
    ws = workbook_add_worksheet(wb, NULL);
    bold = workbook_add_format(wb); format_set_bold(bold);
    if (hdr) {
        for (c = 0; c < t->nheader; c++) worksheet_write_string(ws, 0, (lxw_col_t)c, t->header[c], bold);
        row = 1;
    }
    for (r = 0; r < t->nrows; r++, row++) {
        for (c = 0; c < t->rows[r].n; c++) {
            const cv_cell *cl = &t->rows[r].cells[c]; double dv = 0; int64_t iv = 0; int is_int = 0;
            int ty = cell_type(cl, infer, &dv, &iv, &is_int);
            lxw_format *fm = (!hdr && bold_header && r == 0) ? bold : NULL;
            switch (ty) {
            case CELL_NULL: break;
            case CELL_NUM: worksheet_write_number(ws, (lxw_row_t)row, (lxw_col_t)c, is_int ? (double)iv : dv, fm); break;
            case CELL_BOOL: worksheet_write_boolean(ws, (lxw_row_t)row, (lxw_col_t)c, !strcmp(cl->s, "true"), fm); break;
            default: if (cl->s && *cl->s) worksheet_write_string(ws, (lxw_row_t)row, (lxw_col_t)c, cl->s, fm); break;
            }
        }
    }
    le = workbook_close(wb);
    if (le != LXW_NO_ERROR) return cv_fail(err, CV_E_ENCODE_FAILED, "XLSX writer failed: %s", lxw_strerror(le));
    return CV_OK;
}

/* libxlsxwriter uses narrow fopen: write into a short job temp dir, then move to the (possibly long) target. */
static cv_code table_to_xlsx(const cv_table *t, int infer, int bold_header, const wchar_t *tmp_w, cv_error *err) {
    char *dir = cv_make_tmpdir(err), p[1300]; wchar_t *wp, *wdir; cv_code rc;
    if (!dir) return err && err->code ? err->code : CV_E_IO_ERROR;
    _snprintf(p, sizeof p - 1, "%s%cout.xlsx", dir, 92); p[sizeof p - 1] = 0;
    rc = xlsx_write_at(t, infer, bold_header, p, err);
    wp = cv_wpath(p); wdir = cv_wpath(dir);
    if (rc == CV_OK && (!wp || !MoveFileExW(wp, tmp_w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)))
        rc = cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), NULL, "cannot store XLSX output");
    if (wdir) cv_remove_tree(wdir);
    free(wp); free(wdir); free(dir);
    return rc;
}

typedef struct { int want_idx, cur; const char *want_name; char *found; } sheetsel;
static int sheet_cb(const char *name, void *u) {
    sheetsel *s = (sheetsel *)u;
    if (s->want_name ? !strcmp(name, s->want_name) : s->cur == s->want_idx) { s->found = _strdup(name); return 1; }
    s->cur++;
    return 0;
}

static cv_code xlsx_to_table(const char *path, const cv_data_opts *o, cv_table *t, cv_ctx *ctx, cv_error *err) {
    uint8_t *buf = NULL; size_t n = 0; cv_code rc; xlsxioreader rd; sheetsel sel; xlsxioreadersheet sh;
    uint64_t bytes = 0; cv_cell *tmp = (cv_cell *)malloc(CV_XLSX_MAX_COLS * sizeof(cv_cell));
    if (!tmp) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    if ((rc = cv_read_file(path, (size_t)CV_MAX_DATA_FILE, &buf, &n, err)) != CV_OK) return rc;
    rd = xlsxioread_open_memory(buf, n, 0);
    if (!rd) { free(buf); return cv_fail(err, CV_E_DECODE_FAILED, "not a valid XLSX file"); }
    memset(&sel, 0, sizeof sel);
    sel.want_idx = o->sheet_index; sel.want_name = o->sheet_index < 0 ? o->sheet_name : NULL;
    xlsxioread_list_sheets(rd, sheet_cb, &sel);
    if (!sel.found) { xlsxioread_close(rd); free(buf); return cv_fail(err, CV_E_INVALID_REQUEST, "sheet not found"); }
    sh = xlsxioread_sheet_open(rd, sel.found, XLSXIOREAD_SKIP_EXTRA_CELLS);
    free(sel.found);
    if (!sh) { xlsxioread_close(rd); free(buf); return cv_fail(err, CV_E_DECODE_FAILED, "cannot open worksheet"); }
    rc = CV_OK;
    while (xlsxioread_sheet_next_row(sh)) {
        cv_row *r; char *cell; size_t tn = 0;
        while ((cell = xlsxioread_sheet_next_cell(sh)) != NULL) {
            size_t l = strlen(cell);
            bytes += l;
            if (tn < CV_XLSX_MAX_COLS) { tmp[tn].s = cv_arena_strndup(&t->arena, cell, l); tmp[tn].type = CELL_RAW; tn++; }
            xlsxioread_free(cell);
        }
        if (bytes > CV_MAX_DATA_FILE || t->nrows >= CV_XLSX_MAX_ROWS) { rc = cv_fail(err, CV_E_LIMIT_EXCEEDED, "worksheet too large"); break; }
        r = table_add_row(t, tn);
        if (!r) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); break; }
        memcpy(r->cells, tmp, tn * sizeof(cv_cell));
        if (cv_cancelled(ctx)) { rc = cv_fail(err, CV_E_CANCELLED, "cancelled"); break; }
    }
    xlsxioread_sheet_close(sh);
    xlsxioread_close(rd);
    free(buf); free(tmp);
    return rc;
}

/* ----------------------------------------------------------- dispatcher */
cv_code cv_data_convert(const char *input, const char *fmt, cv_target target, const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx,
                        cv_error *err) {
    cv_code rc; cv_table t; uint8_t *buf = NULL; size_t n = 0; char *u = NULL; size_t un = 0;
    memset(&t, 0, sizeof t);
    if (!strcmp(fmt, "xlsx")) {
        if (target != CV_T_CSV && target != CV_T_JSON) return cv_fail(err, CV_E_UNSUPPORTED_CONVERSION, "unsupported conversion");
        cv_progress(ctx, 0.1, "decode");
        if ((rc = xlsx_to_table(input, &o->data, &t, ctx, err)) != CV_OK) goto out;
        cv_progress(ctx, 0.6, "encode");
        if (target == CV_T_JSON) rc = table_to_json_file(&t, &o->data, tmp_w, ctx, err);
        else {
            /* csv: header handling is implicit (first row is data) */
            rc = csv_write(&t, o->data.csv_out_delimiter, o->data.csv_out_bom, 0, ctx, tmp_w, err);
        }
        goto out;
    }
    cv_progress(ctx, 0.05, "decode");
    if ((rc = cv_read_file(input, (size_t)CV_MAX_DATA_FILE, &buf, &n, err)) != CV_OK) goto out;
    if ((rc = cv_decode_text(buf, n, CV_ENC_AUTO, &u, &un, ctx ? &ctx->warn : NULL, err)) != CV_OK) goto out;
    free(buf); buf = NULL;
    if (cv_cancelled(ctx)) { rc = cv_fail(err, CV_E_CANCELLED, "cancelled"); goto out; }

    if (!strcmp(fmt, "csv") || !strcmp(fmt, "tsv")) {
        int delim = o->data.csv_delimiter;
        if (target != CV_T_JSON && target != CV_T_XLSX) { rc = cv_fail(err, CV_E_UNSUPPORTED_CONVERSION, "unsupported conversion"); goto out; }
        if (!delim) delim = !strcmp(fmt, "tsv") ? '\t' : detect_delim(u, un);
        if ((rc = csv_parse(u, un, delim, &t, ctx, err)) != CV_OK) goto out;
        cv_progress(ctx, 0.5, "process");
        if (target == CV_T_JSON) rc = table_to_json_file(&t, &o->data, tmp_w, ctx, err);
        else {
            if (o->data.header && t.nrows > 0) {
                /* treat the first row as header: bold */
                rc = table_to_xlsx(&t, o->data.infer_types, 1, tmp_w, err);
            } else rc = table_to_xlsx(&t, o->data.infer_types, 0, tmp_w, err);
        }
        goto out;
    }
    if (!strcmp(fmt, "json")) {
        yyjson_doc *doc; yyjson_read_err re;
        if (target != CV_T_CSV && target != CV_T_XLSX && target != CV_T_YAML) { rc = cv_fail(err, CV_E_UNSUPPORTED_CONVERSION, "unsupported conversion"); goto out; }
        if ((rc = cv_json_depth_check(u, un, err)) != CV_OK) goto out;
        doc = yyjson_read_opts(u, un, 0, NULL, &re);
        if (!doc) { rc = cv_fail(err, CV_E_DECODE_FAILED, "invalid JSON at byte %u: %s", (unsigned)re.pos, re.msg); goto out; }
        cv_progress(ctx, 0.4, "process");
        if (target == CV_T_YAML) rc = cv_json_to_yaml_file(yyjson_doc_get_root(doc), tmp_w, err);
        else if ((rc = json_to_table(yyjson_doc_get_root(doc), &t, err)) == CV_OK) {
            if (target == CV_T_CSV) rc = csv_write(&t, o->data.csv_out_delimiter, o->data.csv_out_bom, o->data.header, ctx, tmp_w, err);
            else { if (!o->data.header) { free(t.header); t.header = NULL; t.nheader = 0; } rc = table_to_xlsx(&t, 0, 0, tmp_w, err); }
        }
        yyjson_doc_free(doc);
        goto out;
    }
    if (!strcmp(fmt, "yaml")) {
        if (target != CV_T_JSON) { rc = cv_fail(err, CV_E_UNSUPPORTED_CONVERSION, "unsupported conversion"); goto out; }
        rc = cv_yaml_to_json_file(u, un, o, tmp_w, ctx, err);
        goto out;
    }
    rc = cv_fail(err, CV_E_UNSUPPORTED_CONVERSION, "unsupported conversion");
out:
    free(buf); free(u);
    cv_table_free(&t);
    return rc;
}
