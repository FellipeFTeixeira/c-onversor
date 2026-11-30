/* PDF tools - PdfOperation JSON parsing and validation (docs/pdf-tools.md, contract.ts "PDF tools"). */
#include "pdf_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const pdf_tool_names[PDF_T__COUNT] = {"merge", "split", "remove", "extract", "organize", "rotate",
                                                  "pageNumbers", "crop", "edit", "ocr"};

#define MAX_PATH_CHARS 32000
#define MAX_COORD 1.0e6

/* Sets err (code, message, field = pfx[.key]) and returns code. */
static cv_code ferr(cv_error *e, cv_code c, const char *pfx, const char *key, const char *msg) {
    char f[160];
    if (key && key[0]) _snprintf(f, sizeof f - 1, "%s%s%s", pfx, pfx[0] ? "." : "", key);
    else _snprintf(f, sizeof f - 1, "%s", pfx);
    f[sizeof f - 1] = 0;
    cv_fail(e, c, "%s: %s", f, msg);
    if (e) { strncpy(e->field, f, sizeof e->field - 1); e->field[sizeof e->field - 1] = 0; }
    return c;
}
#define BAD(pfx, key, msg) return ferr(err, CV_E_INVALID_REQUEST, pfx, key, msg)

static yyjson_val *member(yyjson_val *o, const char *key) { return yyjson_obj_get(o, key); }

/* Integer in [lo, hi]; required unless `def_ok`. */
static cv_code get_int(yyjson_val *o, const char *pfx, const char *key, long long lo, long long hi, int required,
                       long long def, long long *out, cv_error *err) {
    yyjson_val *v = member(o, key);
    if (!v || yyjson_is_null(v)) { if (required) BAD(pfx, key, "required"); *out = def; return CV_OK; }
    if (!yyjson_is_int(v)) BAD(pfx, key, "must be an integer");
    {
        long long x = yyjson_is_uint(v) ? (yyjson_get_uint(v) > (uint64_t)INT64_MAX ? INT64_MAX : (long long)yyjson_get_uint(v)) : yyjson_get_sint(v);
        if (x < lo || x > hi) BAD(pfx, key, "out of range");
        *out = x;
    }
    return CV_OK;
}

static cv_code get_num(yyjson_val *o, const char *pfx, const char *key, double lo, double hi, int required, double def,
                       double *out, cv_error *err) {
    yyjson_val *v = member(o, key); double x;
    if (!v || yyjson_is_null(v)) { if (required) BAD(pfx, key, "required"); *out = def; return CV_OK; }
    if (!yyjson_is_num(v)) BAD(pfx, key, "must be a number");
    x = yyjson_get_num(v);
    if (!(x == x) || x < lo || x > hi) BAD(pfx, key, "out of range");
    *out = x;
    return CV_OK;
}

static cv_code get_bool(yyjson_val *o, const char *pfx, const char *key, int required, int def, int *out, cv_error *err) {
    yyjson_val *v = member(o, key);
    if (!v || yyjson_is_null(v)) { if (required) BAD(pfx, key, "required"); *out = def; return CV_OK; }
    if (!yyjson_is_bool(v)) BAD(pfx, key, "must be a boolean");
    *out = yyjson_get_bool(v) ? 1 : 0;
    return CV_OK;
}

static int utf8_chars(const char *s) {
    int n = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

static cv_code get_str(yyjson_val *o, const char *pfx, const char *key, int required, int min_chars, int max_chars,
                       char **out, cv_error *err) {
    yyjson_val *v = member(o, key); const char *s; int n;
    *out = NULL;
    if (!v || yyjson_is_null(v)) { if (required) BAD(pfx, key, "required"); return CV_OK; }
    if (!yyjson_is_str(v)) BAD(pfx, key, "must be a string");
    s = yyjson_get_str(v);
    if (strlen(s) != yyjson_get_len(v)) BAD(pfx, key, "contains NUL");
    n = utf8_chars(s);
    if (n < min_chars || n > max_chars) BAD(pfx, key, "invalid length");
    *out = _strdup(s);
    if (!*out) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    return CV_OK;
}

static cv_code parse_color(const char *s, long *out) {
    int i; long v = 0;
    if (!s || s[0] != '#' || strlen(s) != 7) return CV_E_INVALID_REQUEST;
    for (i = 1; i < 7; i++) {
        char c = s[i]; int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return CV_E_INVALID_REQUEST;
        v = v * 16 + d;
    }
    *out = v;
    return CV_OK;
}

/* Hex colour; `nullable` accepts JSON null (= -1). */
static cv_code get_color(yyjson_val *o, const char *pfx, const char *key, int nullable, int required, long *out, cv_error *err) {
    yyjson_val *v = member(o, key);
    if (!v) { if (required) BAD(pfx, key, "required"); *out = nullable ? -1 : 0; return CV_OK; }
    if (yyjson_is_null(v)) { if (!nullable) BAD(pfx, key, "must not be null"); *out = -1; return CV_OK; }
    if (!yyjson_is_str(v) || parse_color(yyjson_get_str(v), out) != CV_OK) BAD(pfx, key, "must be a #rrggbb colour");
    return CV_OK;
}

static cv_code get_path(yyjson_val *v, const char *pfx, const char *key, char **out, cv_error *err) {
    const char *s;
    *out = NULL;
    if (!v || !yyjson_is_str(v)) BAD(pfx, key, "must be a path string");
    s = yyjson_get_str(v);
    if (!s[0] || strlen(s) != yyjson_get_len(v) || strlen(s) > MAX_PATH_CHARS) BAD(pfx, key, "invalid path");
    *out = _strdup(s);
    if (!*out) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    return CV_OK;
}

static cv_code get_array(yyjson_val *o, const char *pfx, const char *key, int required, size_t min, size_t max,
                         yyjson_val **out, cv_error *err) {
    yyjson_val *v = member(o, key); size_t n;
    *out = NULL;
    if (!v || yyjson_is_null(v)) { if (required) BAD(pfx, key, "required"); return CV_OK; }
    if (!yyjson_is_arr(v)) BAD(pfx, key, "must be an array");
    n = yyjson_arr_size(v);
    if (n < min || n > max) BAD(pfx, key, "wrong number of elements");
    *out = v;
    return CV_OK;
}

static cv_code get_point(yyjson_val *v, const char *pfx, const char *key, pdf_pt *p, cv_error *err) {
    yyjson_val *x, *y;
    if (!v || !yyjson_is_obj(v)) BAD(pfx, key, "must be {x,y}");
    x = yyjson_obj_get(v, "x"); y = yyjson_obj_get(v, "y");
    if (!x || !y || !yyjson_is_num(x) || !yyjson_is_num(y)) BAD(pfx, key, "must be {x,y} numbers");
    p->x = yyjson_get_num(x); p->y = yyjson_get_num(y);
    if (!(fabs(p->x) <= MAX_COORD) || !(fabs(p->y) <= MAX_COORD)) BAD(pfx, key, "coordinate out of range");
    return CV_OK;
}

/* Array of 0-based page indices into *out (malloc). */
static cv_code get_pages(yyjson_val *o, const char *pfx, const char *key, int required, int ascending_unique, int **out,
                         int *n, cv_error *err) {
    yyjson_val *a, *it; size_t i, m; int *r; int prev = -1; cv_code rc;
    *out = NULL; *n = 0;
    if ((rc = get_array(o, pfx, key, required, 1, CV_PDF_MAX_PAGES, &a, err)) != CV_OK) return rc;
    if (!a) return CV_OK;
    m = yyjson_arr_size(a);
    r = (int *)malloc(m * sizeof(int));
    if (!r) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    for (i = 0; i < m; i++) {
        char f[96]; long long x;
        it = yyjson_arr_get(a, i);
        _snprintf(f, sizeof f - 1, "%s.%s[%u]", pfx, key, (unsigned)i); f[sizeof f - 1] = 0;
        if (!yyjson_is_int(it)) { free(r); return ferr(err, CV_E_INVALID_REQUEST, f, NULL, "must be an integer"); }
        x = yyjson_is_uint(it) ? (long long)(yyjson_get_uint(it) > 1000000u ? 1000000u : yyjson_get_uint(it)) : yyjson_get_sint(it);
        if (x < 0 || x >= CV_PDF_MAX_PAGES) { free(r); return ferr(err, CV_E_INVALID_REQUEST, f, NULL, "page index out of range"); }
        if (ascending_unique && (int)x <= prev) { free(r); return ferr(err, CV_E_INVALID_REQUEST, f, NULL, "pages must be ascending without duplicates"); }
        prev = (int)x;
        r[i] = (int)x;
    }
    *out = r; *n = (int)m;
    return CV_OK;
}

static cv_code get_inputs(yyjson_val *o, const char *pfx, size_t min, size_t max, cv_pdf_op *op, cv_error *err) {
    yyjson_val *a; size_t i, n; cv_code rc;
    if ((rc = get_array(o, pfx, "inputs", 1, min, max, &a, err)) != CV_OK) return rc;
    n = yyjson_arr_size(a);
    op->inputs = (char **)calloc(n, sizeof(char *));
    if (!op->inputs) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    op->n_inputs = (int)n;
    for (i = 0; i < n; i++) {
        char f[64];
        _snprintf(f, sizeof f - 1, "%s.inputs[%u]", pfx, (unsigned)i); f[sizeof f - 1] = 0;
        if ((rc = get_path(yyjson_arr_get(a, i), f, NULL, &op->inputs[i], err)) != CV_OK) return rc;
    }
    return CV_OK;
}

static cv_code get_input(yyjson_val *o, const char *pfx, cv_pdf_op *op, cv_error *err) {
    op->inputs = (char **)calloc(1, sizeof(char *));
    if (!op->inputs) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    op->n_inputs = 1;
    if (!member(o, "input")) BAD(pfx, "input", "required");
    return get_path(member(o, "input"), pfx, "input", &op->inputs[0], err);
}

/* ------------------------------------------------------------------ items */
static void item_free(pdf_item *it) {
    int i;
    free(it->pts); free(it->path);
    for (i = 0; i < it->nlines; i++) free(it->lines[i].text);
    free(it->lines);
}

static cv_code parse_points(yyjson_val *it, const char *pfx, const char *key, int min, int max, pdf_item *item,
                            long long *total, cv_error *err) {
    yyjson_val *a; size_t i, n; cv_code rc;
    if ((rc = get_array(it, pfx, key, 1, (size_t)min, (size_t)max, &a, err)) != CV_OK) return rc;
    n = yyjson_arr_size(a);
    item->pts = (pdf_pt *)malloc(n * sizeof(pdf_pt));
    if (!item->pts) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    for (i = 0; i < n; i++) {
        char f[64];
        _snprintf(f, sizeof f - 1, "%s.%s[%u]", pfx, key, (unsigned)i); f[sizeof f - 1] = 0;
        if ((rc = get_point(yyjson_arr_get(a, i), f, NULL, &item->pts[i], err)) != CV_OK) return rc;
    }
    item->npts = (int)n;
    *total += (long long)n;
    if (*total > CV_PDF_MAX_POINTS) return ferr(err, CV_E_LIMIT_EXCEEDED, pfx, key, "too many points in the operation");
    return CV_OK;
}

static cv_code parse_item(yyjson_val *jv, const char *pfx, pdf_item *it, long long *total_pts, cv_error *err) {
    const char *type; long long pg; cv_code rc; char *s = NULL;
    memset(it, 0, sizeof *it);
    it->stroke_color = -1; it->fill_color = -1; it->opacity = 1.0;
    if (!yyjson_is_obj(jv)) BAD(pfx, NULL, "must be an object");
    if (!member(jv, "type") || !yyjson_is_str(member(jv, "type"))) BAD(pfx, "type", "required string");
    type = yyjson_get_str(member(jv, "type"));
    if ((rc = get_int(jv, pfx, "page", 0, CV_PDF_MAX_PAGES - 1, 1, 0, &pg, err)) != CV_OK) return rc;
    it->page = (int)pg;
    if ((rc = get_num(jv, pfx, "opacity", 0.0, 1.0, 1, 1.0, &it->opacity, err)) != CV_OK) return rc;

    if (!strcmp(type, "text")) {
        yyjson_val *a; size_t i, n; long long chars = 0; int fam, b, ital;
        it->type = PI_TEXT;
        if ((rc = get_num(jv, pfx, "x", -MAX_COORD, MAX_COORD, 1, 0, &it->x, err)) != CV_OK) return rc;
        if ((rc = get_num(jv, pfx, "y", -MAX_COORD, MAX_COORD, 1, 0, &it->y, err)) != CV_OK) return rc;
        if ((rc = get_num(jv, pfx, "size", 4.0, 400.0, 1, 12, &it->size, err)) != CV_OK) return rc;
        if ((rc = get_color(jv, pfx, "color", 0, 1, &it->color, err)) != CV_OK) return rc;
        if ((rc = get_str(jv, pfx, "font", 1, 1, 16, &s, err)) != CV_OK) return rc;
        fam = !strcmp(s, "helvetica") ? PDF_FONT_HELVETICA : !strcmp(s, "times") ? PDF_FONT_TIMES : !strcmp(s, "courier") ? PDF_FONT_COURIER : -1;
        free(s);
        if (fam < 0) BAD(pfx, "font", "must be helvetica, times or courier");
        it->font = fam;
        if ((rc = get_bool(jv, pfx, "bold", 1, 0, &b, err)) != CV_OK) return rc;
        if ((rc = get_bool(jv, pfx, "italic", 1, 0, &ital, err)) != CV_OK) return rc;
        it->bold = b; it->italic = ital;
        if ((rc = get_array(jv, pfx, "lines", 1, 1, 1000, &a, err)) != CV_OK) return rc;
        n = yyjson_arr_size(a);
        it->lines = (pdf_line *)calloc(n, sizeof(pdf_line));
        if (!it->lines) return cv_fail(err, CV_E_INTERNAL, "out of memory");
        it->nlines = (int)n;
        for (i = 0; i < n; i++) {
            yyjson_val *ln = yyjson_arr_get(a, i), *t, *dx; char f[80];
            _snprintf(f, sizeof f - 1, "%s.lines[%u]", pfx, (unsigned)i); f[sizeof f - 1] = 0;
            if (!yyjson_is_obj(ln)) BAD(f, NULL, "must be {text,dx}");
            t = yyjson_obj_get(ln, "text"); dx = yyjson_obj_get(ln, "dx");
            if (!t || !yyjson_is_str(t)) BAD(f, "text", "must be a string");
            if (strlen(yyjson_get_str(t)) != yyjson_get_len(t)) BAD(f, "text", "contains NUL");
            if (dx && !yyjson_is_null(dx)) {
                if (!yyjson_is_num(dx) || !(fabs(yyjson_get_num(dx)) <= MAX_COORD)) BAD(f, "dx", "must be a number");
                it->lines[i].dx = yyjson_get_num(dx);
            }
            chars += utf8_chars(yyjson_get_str(t));
            if (chars > 10000) return ferr(err, CV_E_LIMIT_EXCEEDED, f, "text", "text longer than 10000 characters");
            it->lines[i].text = _strdup(yyjson_get_str(t));
            if (!it->lines[i].text) return cv_fail(err, CV_E_INTERNAL, "out of memory");
        }
    } else if (!strcmp(type, "image")) {
        it->type = PI_IMAGE;
        if ((rc = get_num(jv, pfx, "x", -MAX_COORD, MAX_COORD, 1, 0, &it->x, err)) != CV_OK) return rc;
        if ((rc = get_num(jv, pfx, "y", -MAX_COORD, MAX_COORD, 1, 0, &it->y, err)) != CV_OK) return rc;
        if ((rc = get_num(jv, pfx, "width", 0.01, MAX_COORD, 1, 1, &it->w, err)) != CV_OK) return rc;
        if ((rc = get_num(jv, pfx, "height", 0.01, MAX_COORD, 1, 1, &it->h, err)) != CV_OK) return rc;
        if (!member(jv, "path")) BAD(pfx, "path", "required");
        if ((rc = get_path(member(jv, "path"), pfx, "path", &it->path, err)) != CV_OK) return rc;
    } else if (!strcmp(type, "ink")) {
        it->type = PI_INK;
        if ((rc = parse_points(jv, pfx, "points", 1, 20000, it, total_pts, err)) != CV_OK) return rc;
        if ((rc = get_num(jv, pfx, "strokeWidth", 0.25, 100.0, 1, 1, &it->stroke_w, err)) != CV_OK) return rc;
        if ((rc = get_color(jv, pfx, "color", 0, 1, &it->color, err)) != CV_OK) return rc;
    } else if (!strcmp(type, "rect") || !strcmp(type, "ellipse") || !strcmp(type, "line") || !strcmp(type, "arrow") ||
               !strcmp(type, "polygon")) {
        int is_box = !strcmp(type, "rect") || !strcmp(type, "ellipse");
        int is_seg = !strcmp(type, "line") || !strcmp(type, "arrow");
        it->type = !strcmp(type, "rect") ? PI_RECT : !strcmp(type, "ellipse") ? PI_ELLIPSE : !strcmp(type, "line") ? PI_LINE :
                   !strcmp(type, "arrow") ? PI_ARROW : PI_POLYGON;
        if ((rc = get_color(jv, pfx, "strokeColor", 1, 1, &it->stroke_color, err)) != CV_OK) return rc;
        if ((rc = get_color(jv, pfx, "fillColor", 1, 0, &it->fill_color, err)) != CV_OK) return rc;
        if ((rc = get_num(jv, pfx, "strokeWidth", 0.25, 100.0, 1, 1, &it->stroke_w, err)) != CV_OK) return rc;
        if (is_box) {
            if ((rc = get_num(jv, pfx, "x", -MAX_COORD, MAX_COORD, 1, 0, &it->x, err)) != CV_OK) return rc;
            if ((rc = get_num(jv, pfx, "y", -MAX_COORD, MAX_COORD, 1, 0, &it->y, err)) != CV_OK) return rc;
            if ((rc = get_num(jv, pfx, "width", 0.0, MAX_COORD, 1, 0, &it->w, err)) != CV_OK) return rc;
            if ((rc = get_num(jv, pfx, "height", 0.0, MAX_COORD, 1, 0, &it->h, err)) != CV_OK) return rc;
            if ((rc = get_num(jv, pfx, "rotation", -1.0e6, 1.0e6, 0, 0, &it->rotation, err)) != CV_OK) return rc;
        } else if (is_seg) {
            if ((rc = get_point(member(jv, "from"), pfx, "from", &it->from, err)) != CV_OK) return rc;
            if ((rc = get_point(member(jv, "to"), pfx, "to", &it->to, err)) != CV_OK) return rc;
            if (it->stroke_color < 0) BAD(pfx, "strokeColor", "line and arrow need a stroke colour");
        } else {
            int closed;
            if ((rc = parse_points(jv, pfx, "points", 2, 1000, it, total_pts, err)) != CV_OK) return rc;
            if ((rc = get_bool(jv, pfx, "closed", 1, 0, &closed, err)) != CV_OK) return rc;
            it->closed = closed;
            if (!closed && it->stroke_color < 0) BAD(pfx, "strokeColor", "an open polygon needs a stroke colour");
        }
    } else BAD(pfx, "type", "unknown item type");
    return CV_OK;
}

/* ------------------------------------------------------------------ parse */
cv_code cv_pdf_op_from_json(yyjson_val *jo, cv_pdf_op **out, cv_error *err) {
    cv_pdf_op *op = NULL; const char *tool; int t; cv_code rc = CV_OK; long long v;
    *out = NULL;
    if (!jo || !yyjson_is_obj(jo)) return ferr(err, CV_E_INVALID_REQUEST, "op", NULL, "must be an object");
    if (!member(jo, "tool") || !yyjson_is_str(member(jo, "tool"))) return ferr(err, CV_E_INVALID_REQUEST, "op", "tool", "required string");
    tool = yyjson_get_str(member(jo, "tool"));
    for (t = 0; t < PDF_T__COUNT; t++) if (!strcmp(tool, pdf_tool_names[t])) break;
    if (t == PDF_T__COUNT) return ferr(err, CV_E_INVALID_REQUEST, "op", "tool", "unknown tool");
    op = (cv_pdf_op *)calloc(1, sizeof *op);
    if (!op) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    op->tool = t;
    op->box[0] = op->box[1] = 0; op->box[2] = op->box[3] = 1;

    switch (t) {
    case PDF_T_MERGE:
        if ((rc = get_inputs(jo, "op", 2, CV_PDF_MAX_INPUTS, op, err)) != CV_OK) goto fail;
        if ((rc = get_str(jo, "op", "outputName", 0, 1, 255, &op->output_name, err)) != CV_OK) goto fail;
        break;
    case PDF_T_SPLIT: {
        char *mode = NULL;
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if ((rc = get_str(jo, "op", "mode", 1, 1, 32, &mode, err)) != CV_OK) goto fail;
        if (!strcmp(mode, "every_page")) op->split_mode = PDF_SPLIT_EVERY_PAGE;
        else if (!strcmp(mode, "every_n")) {
            op->split_mode = PDF_SPLIT_EVERY_N;
            if ((rc = get_int(jo, "op", "n", 1, CV_PDF_MAX_PAGES, 1, 1, &v, err)) != CV_OK) { free(mode); goto fail; }
            op->split_n = (int)v;
        } else if (!strcmp(mode, "ranges")) {
            yyjson_val *a; size_t i, n;
            op->split_mode = PDF_SPLIT_RANGES;
            if ((rc = get_array(jo, "op", "ranges", 1, 1, 500, &a, err)) != CV_OK) { free(mode); goto fail; }
            n = yyjson_arr_size(a);
            op->ranges = (int (*)[2])calloc(n, sizeof(int[2]));
            if (!op->ranges) { free(mode); rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
            op->n_ranges = (int)n;
            for (i = 0; i < n; i++) {
                yyjson_val *r = yyjson_arr_get(a, i), *x, *y; char f[64]; long long lo, hi;
                _snprintf(f, sizeof f - 1, "op.ranges[%u]", (unsigned)i); f[sizeof f - 1] = 0;
                if (!yyjson_is_arr(r) || yyjson_arr_size(r) != 2) { free(mode); rc = ferr(err, CV_E_INVALID_REQUEST, f, NULL, "must be [first, last]"); goto fail; }
                x = yyjson_arr_get(r, 0); y = yyjson_arr_get(r, 1);
                if (!yyjson_is_int(x) || !yyjson_is_int(y)) { free(mode); rc = ferr(err, CV_E_INVALID_REQUEST, f, NULL, "must be integers"); goto fail; }
                lo = yyjson_is_uint(x) ? (long long)yyjson_get_uint(x) : yyjson_get_sint(x);
                hi = yyjson_is_uint(y) ? (long long)yyjson_get_uint(y) : yyjson_get_sint(y);
                if (lo < 0 || hi < lo || hi >= CV_PDF_MAX_PAGES) { free(mode); rc = ferr(err, CV_E_INVALID_REQUEST, f, NULL, "invalid range"); goto fail; }
                op->ranges[i][0] = (int)lo; op->ranges[i][1] = (int)hi;
            }
        } else { free(mode); rc = ferr(err, CV_E_INVALID_REQUEST, "op", "mode", "must be every_page, every_n or ranges"); goto fail; }
        free(mode);
        break;
    }
    case PDF_T_REMOVE:
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if ((rc = get_pages(jo, "op", "pages", 1, 0, &op->pages, &op->n_pages, err)) != CV_OK) goto fail;
        break;
    case PDF_T_EXTRACT:
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if ((rc = get_pages(jo, "op", "pages", 1, 0, &op->pages, &op->n_pages, err)) != CV_OK) goto fail;
        if ((rc = get_bool(jo, "op", "separate", 0, 0, &op->separate, err)) != CV_OK) goto fail;
        break;
    case PDF_T_ORGANIZE: {
        yyjson_val *a; size_t i, n;
        if ((rc = get_inputs(jo, "op", 1, CV_PDF_MAX_INPUTS, op, err)) != CV_OK) goto fail;
        if ((rc = get_str(jo, "op", "outputName", 0, 1, 255, &op->output_name, err)) != CV_OK) goto fail;
        if ((rc = get_array(jo, "op", "pages", 1, 1, CV_PDF_MAX_PAGES, &a, err)) != CV_OK) goto fail;
        n = yyjson_arr_size(a);
        op->org = (pdf_orgpage *)calloc(n, sizeof(pdf_orgpage));
        if (!op->org) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
        op->n_org = (int)n;
        for (i = 0; i < n; i++) {
            yyjson_val *e = yyjson_arr_get(a, i); char f[64]; long long file, page, rot;
            _snprintf(f, sizeof f - 1, "op.pages[%u]", (unsigned)i); f[sizeof f - 1] = 0;
            if (!yyjson_is_obj(e)) { rc = ferr(err, CV_E_INVALID_REQUEST, f, NULL, "must be {file,page,rotate?}"); goto fail; }
            if ((rc = get_int(e, f, "file", 0, op->n_inputs - 1, 1, 0, &file, err)) != CV_OK) goto fail;
            if ((rc = get_int(e, f, "page", 0, CV_PDF_MAX_PAGES - 1, 1, 0, &page, err)) != CV_OK) goto fail;
            if ((rc = get_int(e, f, "rotate", 0, 270, 0, 0, &rot, err)) != CV_OK) goto fail;
            if (rot % 90) { rc = ferr(err, CV_E_INVALID_REQUEST, f, "rotate", "must be 0, 90, 180 or 270"); goto fail; }
            op->org[i].file = (int)file; op->org[i].page = (int)page; op->org[i].rotate = (int)rot;
        }
        break;
    }
    case PDF_T_ROTATE: {
        yyjson_val *a; size_t i, n;
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if ((rc = get_array(jo, "op", "rotations", 1, 1, CV_PDF_MAX_PAGES, &a, err)) != CV_OK) goto fail;
        n = yyjson_arr_size(a);
        op->rots = (pdf_rot *)calloc(n, sizeof(pdf_rot));
        if (!op->rots) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
        op->n_rots = (int)n;
        for (i = 0; i < n; i++) {
            yyjson_val *e = yyjson_arr_get(a, i); char f[64]; long long page, ang;
            _snprintf(f, sizeof f - 1, "op.rotations[%u]", (unsigned)i); f[sizeof f - 1] = 0;
            if (!yyjson_is_obj(e)) { rc = ferr(err, CV_E_INVALID_REQUEST, f, NULL, "must be {page,angle}"); goto fail; }
            if ((rc = get_int(e, f, "page", 0, CV_PDF_MAX_PAGES - 1, 1, 0, &page, err)) != CV_OK) goto fail;
            if ((rc = get_int(e, f, "angle", 90, 270, 1, 90, &ang, err)) != CV_OK) goto fail;
            if (ang % 90) { rc = ferr(err, CV_E_INVALID_REQUEST, f, "angle", "must be 90, 180 or 270"); goto fail; }
            op->rots[i].page = (int)page; op->rots[i].angle = (int)ang;
        }
        break;
    }
    case PDF_T_PAGENUMBERS: {
        char *pos = NULL;
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if (member(jo, "pages") && !yyjson_is_null(member(jo, "pages"))) {
            if ((rc = get_pages(jo, "op", "pages", 0, 1, &op->pages, &op->n_pages, err)) != CV_OK) goto fail;
            op->has_pages = 1;
        }
        if ((rc = get_int(jo, "op", "startAt", 0, 100000, 1, 1, &v, err)) != CV_OK) goto fail;
        op->start_at = (int)v;
        if ((rc = get_str(jo, "op", "format", 1, 1, 64, &op->format, err)) != CV_OK) goto fail;
        if ((rc = get_str(jo, "op", "position", 1, 1, 32, &pos, err)) != CV_OK) goto fail;
        if (!strcmp(pos, "top-left")) op->position = PDF_POS_TL;
        else if (!strcmp(pos, "top-center")) op->position = PDF_POS_TC;
        else if (!strcmp(pos, "top-right")) op->position = PDF_POS_TR;
        else if (!strcmp(pos, "bottom-left")) op->position = PDF_POS_BL;
        else if (!strcmp(pos, "bottom-center")) op->position = PDF_POS_BC;
        else if (!strcmp(pos, "bottom-right")) op->position = PDF_POS_BR;
        else { free(pos); rc = ferr(err, CV_E_INVALID_REQUEST, "op", "position", "unknown position"); goto fail; }
        free(pos);
        if ((rc = get_num(jo, "op", "marginPt", 0.0, 144.0, 1, 0, &op->margin, err)) != CV_OK) goto fail;
        if ((rc = get_num(jo, "op", "size", 4.0, 72.0, 1, 12, &op->size, err)) != CV_OK) goto fail;
        if ((rc = get_color(jo, "op", "color", 0, 1, &op->color, err)) != CV_OK) goto fail;
        break;
    }
    case PDF_T_CROP: {
        yyjson_val *b = member(jo, "box"); double x, y, w, h;
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if (!b || !yyjson_is_obj(b)) { rc = ferr(err, CV_E_INVALID_REQUEST, "op", "box", "must be {x,y,width,height}"); goto fail; }
        if ((rc = get_num(b, "op.box", "x", 0.0, 1.0, 1, 0, &x, err)) != CV_OK) goto fail;
        if ((rc = get_num(b, "op.box", "y", 0.0, 1.0, 1, 0, &y, err)) != CV_OK) goto fail;
        if ((rc = get_num(b, "op.box", "width", 0.01, 1.0, 1, 1, &w, err)) != CV_OK) goto fail;
        if ((rc = get_num(b, "op.box", "height", 0.01, 1.0, 1, 1, &h, err)) != CV_OK) goto fail;
        if (x + w > 1.0 + 1e-9) { rc = ferr(err, CV_E_INVALID_REQUEST, "op.box", "width", "x + width exceeds 1"); goto fail; }
        if (y + h > 1.0 + 1e-9) { rc = ferr(err, CV_E_INVALID_REQUEST, "op.box", "height", "y + height exceeds 1"); goto fail; }
        op->box[0] = x; op->box[1] = y; op->box[2] = w; op->box[3] = h;
        if (member(jo, "pages") && !yyjson_is_null(member(jo, "pages"))) {
            if ((rc = get_pages(jo, "op", "pages", 0, 0, &op->pages, &op->n_pages, err)) != CV_OK) goto fail;
            op->has_pages = 1;
        }
        break;
    }
    case PDF_T_EDIT: {
        yyjson_val *a; size_t i, n; long long total = 0;
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if ((rc = get_array(jo, "op", "items", 1, 1, CV_PDF_MAX_ITEMS, &a, err)) != CV_OK) goto fail;
        n = yyjson_arr_size(a);
        op->items = (pdf_item *)calloc(n, sizeof(pdf_item));
        if (!op->items) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
        for (i = 0; i < n; i++) {
            char f[64];
            _snprintf(f, sizeof f - 1, "op.items[%u]", (unsigned)i); f[sizeof f - 1] = 0;
            op->n_items = (int)i + 1;     /* so partially parsed items are freed */
            if ((rc = parse_item(yyjson_arr_get(a, i), f, &op->items[i], &total, err)) != CV_OK) goto fail;
        }
        break;
    }
    case PDF_T_OCR: {
        if ((rc = get_input(jo, "op", op, err)) != CV_OK) goto fail;
        if ((rc = get_str(jo, "op", "language", 1, 1, 32, &op->language, err)) != CV_OK) goto fail;
        if ((rc = get_bool(jo, "op", "skipPagesWithText", 0, 1, &op->skip_text, err)) != CV_OK) goto fail;
        break;
    }
    }
    {
        int i;
        op->input_ptrs = (const char **)calloc((size_t)op->n_inputs + 1, sizeof(char *));
        if (!op->input_ptrs) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto fail; }
        for (i = 0; i < op->n_inputs; i++) op->input_ptrs[i] = op->inputs[i];
    }
    *out = op;
    return CV_OK;
fail:
    cv_pdf_op_free(op);
    return rc;
}

void cv_pdf_op_free(cv_pdf_op *op) {
    int i;
    if (!op) return;
    for (i = 0; i < op->n_inputs; i++) free(op->inputs[i]);
    free(op->inputs); free(op->input_ptrs); free(op->output_name);
    free(op->ranges); free(op->pages); free(op->org); free(op->rots); free(op->format); free(op->language);
    for (i = 0; i < op->n_items; i++) item_free(&op->items[i]);
    free(op->items);
    free(op);
}

const char *cv_pdf_op_tool(const cv_pdf_op *op) {
    return op && op->tool >= 0 && op->tool < PDF_T__COUNT ? pdf_tool_names[op->tool] : "";
}

int cv_pdf_op_inputs(const cv_pdf_op *op, const char *const **inputs) {
    if (!op) { *inputs = NULL; return 0; }
    *inputs = op->input_ptrs;
    return op->n_inputs;
}
