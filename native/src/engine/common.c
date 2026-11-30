/* Errors, warnings, target names, option parsing, wire JSON helpers. */
#include "engine.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static const char *k_code_names[CV_E__COUNT] = {
    "ok", "invalid_request", "unknown_command", "protocol_mismatch", "not_found", "access_denied",
    "unsupported_format", "unsupported_conversion", "unsupported_structure", "decode_failed",
    "encode_failed", "too_large", "limit_exceeded", "libreoffice_missing", "libreoffice_failed", "timeout",
    "cancelled", "io_error", "busy", "internal", "pdf_password_required", "ocr_unavailable"};

const char *cv_code_name(cv_code c) { return (c >= 0 && c < CV_E__COUNT) ? k_code_names[c] : "internal"; }

void cv_error_clear(cv_error *e) {
    if (!e) return;
    memset(e, 0, sizeof *e);
    e->job_index = -1;
    e->exit_code = -1;
}

cv_code cv_fail(cv_error *e, cv_code c, const char *fmt, ...) {
    if (e) {
        va_list ap;
        cv_error_clear(e);
        e->code = c;
        va_start(ap, fmt);
        _vsnprintf(e->message, sizeof e->message - 1, fmt, ap);
        va_end(ap);
    }
    return c;
}

cv_code cv_code_from_win32(DWORD w) {
    switch (w) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME: return CV_E_NOT_FOUND;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: return CV_E_ACCESS_DENIED;
    default: return CV_E_IO_ERROR;
    }
}

cv_code cv_fail_win32(cv_error *e, cv_code c, DWORD win32, const char *path, const char *what) {
    if (c == CV_E_IO_ERROR) c = cv_code_from_win32(win32);
    if (e) {
        cv_fail(e, c, "%s (win32 error %lu)", what ? what : "I/O error", (unsigned long)win32);
        e->win32 = win32;
        if (path) { strncpy(e->path, path, sizeof e->path - 1); }
    }
    return c;
}

void cv_warn(cv_warnings *w, const char *id) {
    int i;
    if (!w || !id) return;
    for (i = 0; i < w->n; i++) if (strcmp(w->ids[i], id) == 0) return;
    if (w->n < (int)(sizeof w->ids / sizeof w->ids[0])) w->ids[w->n++] = id;
}

void cv_progress(cv_ctx *c, double p, const char *stage) {
    if (c && c->on_progress) c->on_progress(c->user, p, stage);
}

/* -------------------------------------------------------------- targets */
static const char *k_target_names[CV_T__COUNT] = {"png", "jpg", "webp", "bmp", "gif", "tiff", "ico",
                                                  "pdf", "csv", "json", "xlsx", "yaml", "text"};
const char *cv_target_name(cv_target t) { return (t >= 0 && t < CV_T__COUNT) ? k_target_names[t] : "?"; }
int cv_target_parse(const char *s, cv_target *t) {
    int i;
    if (!s) return 0;
    for (i = 0; i < CV_T__COUNT; i++)
        if (strcmp(s, k_target_names[i]) == 0) { *t = (cv_target)i; return 1; }
    return 0;
}
const char *cv_target_ext(cv_target t) {
    return t == CV_T_TEXT ? NULL : cv_target_name(t);
}

/* -------------------------------------------------------------- options */
static const char *k_enc_names[] = {"utf-8", "utf-8-bom", "utf-16le", "utf-16be", "windows-1252", "iso-8859-1"};
cv_code cv_text_enc_parse(const char *s, int *out) {
    int i;
    if (!s) return CV_E_INVALID_REQUEST;
    for (i = 0; i < 6; i++) if (strcmp(s, k_enc_names[i]) == 0) { *out = i; return CV_OK; }
    return CV_E_INVALID_REQUEST;
}
const char *cv_text_enc_name(int e) { return (e >= 0 && e < 6) ? k_enc_names[e] : "utf-8"; }

void cv_options_defaults(cv_options *o) {
    static const int ico[] = {16, 32, 48, 256};
    memset(o, 0, sizeof *o);
    o->image.quality = 85;
    o->image.strip_metadata = 1;
    o->image.background = 0xFFFFFF;
    o->image.resize.mode = 0;
    memcpy(o->image.ico_sizes, ico, sizeof ico);
    o->image.n_ico = 4;
    o->pdf.page_size = 1;
    o->pdf.margin_mm = 10;
    o->data.csv_delimiter = 0;
    o->data.csv_out_delimiter = ',';
    o->data.header = 1;
    o->data.json_indent = 2;
    o->data.infer_types = 1;
    o->data.sheet_index = 0;
    o->text.encoding = CV_ENC_UTF8;
    o->text.source_encoding = CV_ENC_AUTO;
    o->text.eol = CV_EOL_KEEP;
}

#define BAD(f, msg) do { cv_code c_ = cv_fail(err, CV_E_INVALID_REQUEST, "%s", msg); if (err) { strncpy(err->field, f, sizeof err->field - 1); } return c_; } while (0)

static int get_bool(yyjson_val *o, const char *k, int *dst, const char *field, cv_error *err, cv_code *rc) {
    yyjson_val *v = yyjson_obj_get(o, k);
    (void)field;
    if (!v) return 1;
    if (!yyjson_is_bool(v)) { *rc = cv_fail(err, CV_E_INVALID_REQUEST, "%s must be a boolean", k); if (err) strncpy(err->field, field, sizeof err->field - 1); return 0; }
    *dst = yyjson_get_bool(v);
    return 1;
}
static int get_int(yyjson_val *o, const char *k, int *dst, int lo, int hi, const char *field, cv_error *err, cv_code *rc) {
    yyjson_val *v = yyjson_obj_get(o, k);
    if (!v) return 1;
    if (!yyjson_is_num(v) || yyjson_get_num(v) != floor(yyjson_get_num(v)) || yyjson_get_num(v) < lo || yyjson_get_num(v) > hi) {
        *rc = cv_fail(err, CV_E_INVALID_REQUEST, "%s out of range", k);
        if (err) strncpy(err->field, field, sizeof err->field - 1);
        return 0;
    }
    *dst = (int)yyjson_get_num(v);
    return 1;
}

static int parse_hex_color(const char *s, uint32_t *out) {
    uint32_t v = 0; int i;
    if (!s || s[0] != '#' || strlen(s) != 7) return 0;
    for (i = 1; i < 7; i++) {
        char c = s[i]; int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return 0;
        v = v * 16 + (uint32_t)d;
    }
    *out = v;
    return 1;
}

cv_code cv_options_apply_json(cv_options *o, yyjson_val *obj, cv_error *err) {
    yyjson_val *img, *pdf, *dat, *txt, *v;
    cv_code rc = CV_OK;
    if (!obj || yyjson_is_null(obj)) return CV_OK;
    if (!yyjson_is_obj(obj)) BAD("options", "options must be an object");

    img = yyjson_obj_get(obj, "image");
    if (img && !yyjson_is_null(img)) {
        if (!yyjson_is_obj(img)) BAD("options.image", "image must be an object");
        if (!get_int(img, "quality", &o->image.quality, 1, 100, "options.image.quality", err, &rc)) return rc;
        if (!get_bool(img, "lossless", &o->image.lossless, "options.image.lossless", err, &rc)) return rc;
        if (!get_bool(img, "stripMetadata", &o->image.strip_metadata, "options.image.stripMetadata", err, &rc)) return rc;
        v = yyjson_obj_get(img, "background");
        if (v) {
            if (!yyjson_is_str(v) || !parse_hex_color(yyjson_get_str(v), &o->image.background)) BAD("options.image.background", "background must be #rrggbb");
        }
        v = yyjson_obj_get(img, "icoSizes");
        if (v) {
            size_t i, max; yyjson_val *it; int n = 0; int tmp[8];
            if (!yyjson_is_arr(v)) BAD("options.image.icoSizes", "icoSizes must be an array");
            yyjson_arr_foreach(v, i, max, it) {
                static const int ok[] = {16, 24, 32, 48, 64, 128, 256}; int k, good = 0, val;
                if (!yyjson_is_num(it)) BAD("options.image.icoSizes", "invalid size");
                val = (int)yyjson_get_num(it);
                for (k = 0; k < 7; k++) if (ok[k] == val) good = 1;
                if (!good || n >= 8) BAD("options.image.icoSizes", "invalid size");
                tmp[n++] = val;
            }
            if (n == 0) BAD("options.image.icoSizes", "icoSizes must not be empty");
            memcpy(o->image.ico_sizes, tmp, sizeof(int) * (size_t)n);
            o->image.n_ico = n;
        }
        v = yyjson_obj_get(img, "resize");
        if (v && !yyjson_is_null(v)) {
            yyjson_val *m = yyjson_obj_get(v, "mode"); const char *ms;
            if (!yyjson_is_obj(v)) BAD("options.image.resize", "resize must be an object");
            if (m) {
                ms = yyjson_get_str(m);
                if (!ms) BAD("options.image.resize.mode", "mode must be a string");
                if (!strcmp(ms, "none")) o->image.resize.mode = 0;
                else if (!strcmp(ms, "fit")) o->image.resize.mode = 1;
                else if (!strcmp(ms, "exact")) o->image.resize.mode = 2;
                else if (!strcmp(ms, "percent")) o->image.resize.mode = 3;
                else BAD("options.image.resize.mode", "unknown resize mode");
            }
            if (!get_int(v, "width", &o->image.resize.width, 1, 30000, "options.image.resize.width", err, &rc)) return rc;
            if (!get_int(v, "height", &o->image.resize.height, 1, 30000, "options.image.resize.height", err, &rc)) return rc;
            if (!get_int(v, "percent", &o->image.resize.percent, 1, 1000, "options.image.resize.percent", err, &rc)) return rc;
            if (!get_bool(v, "allowUpscale", &o->image.resize.allow_upscale, "options.image.resize.allowUpscale", err, &rc)) return rc;
            if (o->image.resize.mode == 1 && !o->image.resize.width && !o->image.resize.height) BAD("options.image.resize", "fit needs width or height");
            if (o->image.resize.mode == 2 && (!o->image.resize.width || !o->image.resize.height)) BAD("options.image.resize", "exact needs width and height");
            if (o->image.resize.mode == 3 && !o->image.resize.percent) BAD("options.image.resize.percent", "percent required");
        }
    }

    pdf = yyjson_obj_get(obj, "pdf");
    if (pdf && !yyjson_is_null(pdf)) {
        if (!yyjson_is_obj(pdf)) BAD("options.pdf", "pdf must be an object");
        v = yyjson_obj_get(pdf, "pageSize");
        if (v) {
            const char *s = yyjson_get_str(v);
            if (s && !strcmp(s, "image")) o->pdf.page_size = 0;
            else if (s && !strcmp(s, "a4")) o->pdf.page_size = 1;
            else if (s && !strcmp(s, "letter")) o->pdf.page_size = 2;
            else BAD("options.pdf.pageSize", "invalid pageSize");
        }
        v = yyjson_obj_get(pdf, "orientation");
        if (v) {
            const char *s = yyjson_get_str(v);
            if (s && !strcmp(s, "auto")) o->pdf.orientation = 0;
            else if (s && !strcmp(s, "portrait")) o->pdf.orientation = 1;
            else if (s && !strcmp(s, "landscape")) o->pdf.orientation = 2;
            else BAD("options.pdf.orientation", "invalid orientation");
        }
        v = yyjson_obj_get(pdf, "marginMm");
        if (v) {
            if (!yyjson_is_num(v) || yyjson_get_num(v) < 0 || yyjson_get_num(v) > 50) BAD("options.pdf.marginMm", "marginMm must be 0..50");
            o->pdf.margin_mm = yyjson_get_num(v);
        }
        v = yyjson_obj_get(pdf, "outputName");
        if (v && !yyjson_is_null(v)) {
            const char *s = yyjson_get_str(v);
            if (!s || strlen(s) >= sizeof o->pdf.output_name || strpbrk(s, "\\/:*?\"<>|")) BAD("options.pdf.outputName", "invalid outputName");
            strcpy(o->pdf.output_name, s);
        }
    }

    dat = yyjson_obj_get(obj, "data");
    if (dat && !yyjson_is_null(dat)) {
        if (!yyjson_is_obj(dat)) BAD("options.data", "data must be an object");
        v = yyjson_obj_get(dat, "csvDelimiter");
        if (v) {
            const char *s = yyjson_get_str(v);
            if (s && !strcmp(s, "auto")) o->data.csv_delimiter = 0;
            else if (s && strlen(s) == 1 && strchr(",;\t|", s[0])) o->data.csv_delimiter = s[0];
            else BAD("options.data.csvDelimiter", "invalid csvDelimiter");
        }
        v = yyjson_obj_get(dat, "csvOutputDelimiter");
        if (v) {
            const char *s = yyjson_get_str(v);
            if (s && strlen(s) == 1 && strchr(",;\t", s[0])) o->data.csv_out_delimiter = s[0];
            else BAD("options.data.csvOutputDelimiter", "invalid csvOutputDelimiter");
        }
        if (!get_bool(dat, "csvOutputBom", &o->data.csv_out_bom, "options.data.csvOutputBom", err, &rc)) return rc;
        if (!get_bool(dat, "csvHeader", &o->data.header, "options.data.csvHeader", err, &rc)) return rc;
        if (!get_bool(dat, "inferTypes", &o->data.infer_types, "options.data.inferTypes", err, &rc)) return rc;
        v = yyjson_obj_get(dat, "jsonIndent");
        if (v) {
            double d = yyjson_is_num(v) ? yyjson_get_num(v) : -1;
            if (d != 0 && d != 2 && d != 4) BAD("options.data.jsonIndent", "jsonIndent must be 0, 2 or 4");
            o->data.json_indent = (int)d;
        }
        v = yyjson_obj_get(dat, "sheet");
        if (v && !yyjson_is_null(v)) {
            if (yyjson_is_str(v)) {
                if (strlen(yyjson_get_str(v)) >= sizeof o->data.sheet_name) BAD("options.data.sheet", "sheet name too long");
                strcpy(o->data.sheet_name, yyjson_get_str(v));
                o->data.sheet_index = -1;
            } else if (yyjson_is_num(v) && yyjson_get_num(v) >= 0 && yyjson_get_num(v) < 1000) {
                o->data.sheet_index = (int)yyjson_get_num(v);
            } else BAD("options.data.sheet", "invalid sheet");
        }
    }

    txt = yyjson_obj_get(obj, "text");
    if (txt && !yyjson_is_null(txt)) {
        if (!yyjson_is_obj(txt)) BAD("options.text", "text must be an object");
        v = yyjson_obj_get(txt, "encoding");
        if (v) { int e; if (cv_text_enc_parse(yyjson_get_str(v), &e)) BAD("options.text.encoding", "invalid encoding"); o->text.encoding = e; }
        v = yyjson_obj_get(txt, "sourceEncoding");
        if (v) {
            const char *s = yyjson_get_str(v); int e;
            if (s && !strcmp(s, "auto")) o->text.source_encoding = CV_ENC_AUTO;
            else if (!cv_text_enc_parse(s, &e)) o->text.source_encoding = e;
            else BAD("options.text.sourceEncoding", "invalid sourceEncoding");
        }
        v = yyjson_obj_get(txt, "eol");
        if (v) {
            const char *s = yyjson_get_str(v);
            if (s && !strcmp(s, "keep")) o->text.eol = CV_EOL_KEEP;
            else if (s && !strcmp(s, "lf")) o->text.eol = CV_EOL_LF;
            else if (s && !strcmp(s, "crlf")) o->text.eol = CV_EOL_CRLF;
            else if (s && !strcmp(s, "cr")) o->text.eol = CV_EOL_CR;
            else BAD("options.text.eol", "invalid eol");
        }
    }
    return CV_OK;
}

yyjson_mut_val *cv_options_to_json(yyjson_mut_doc *d, const cv_options *o) {
    yyjson_mut_val *root = yyjson_mut_obj(d), *img = yyjson_mut_obj(d), *rs = yyjson_mut_obj(d);
    yyjson_mut_val *pdf = yyjson_mut_obj(d), *dat = yyjson_mut_obj(d), *txt = yyjson_mut_obj(d), *arr;
    static const char *modes[] = {"none", "fit", "exact", "percent"};
    static const char *ps[] = {"image", "a4", "letter"};
    static const char *or_[] = {"auto", "portrait", "landscape"};
    static const char *eol[] = {"keep", "lf", "crlf", "cr"};
    char col[16]; char dl[2] = {0, 0}; int i;
    yyjson_mut_obj_add_int(d, img, "quality", o->image.quality);
    yyjson_mut_obj_add_bool(d, img, "lossless", o->image.lossless != 0);
    yyjson_mut_obj_add_bool(d, img, "stripMetadata", o->image.strip_metadata != 0);
    snprintf(col, sizeof col, "#%06x", (unsigned)(o->image.background & 0xFFFFFF));
    yyjson_mut_obj_add_strcpy(d, img, "background", col);
    arr = yyjson_mut_arr(d);
    for (i = 0; i < o->image.n_ico; i++) yyjson_mut_arr_add_int(d, arr, o->image.ico_sizes[i]);
    yyjson_mut_obj_add_val(d, img, "icoSizes", arr);
    yyjson_mut_obj_add_str(d, rs, "mode", modes[o->image.resize.mode]);
    if (o->image.resize.width) yyjson_mut_obj_add_int(d, rs, "width", o->image.resize.width);
    if (o->image.resize.height) yyjson_mut_obj_add_int(d, rs, "height", o->image.resize.height);
    if (o->image.resize.percent) yyjson_mut_obj_add_int(d, rs, "percent", o->image.resize.percent);
    yyjson_mut_obj_add_bool(d, rs, "allowUpscale", o->image.resize.allow_upscale != 0);
    yyjson_mut_obj_add_val(d, img, "resize", rs);
    yyjson_mut_obj_add_str(d, pdf, "pageSize", ps[o->pdf.page_size]);
    yyjson_mut_obj_add_str(d, pdf, "orientation", or_[o->pdf.orientation]);
    yyjson_mut_obj_add_real(d, pdf, "marginMm", o->pdf.margin_mm);
    if (o->pdf.output_name[0]) yyjson_mut_obj_add_strcpy(d, pdf, "outputName", o->pdf.output_name);
    if (o->data.csv_delimiter) { dl[0] = (char)o->data.csv_delimiter; yyjson_mut_obj_add_strcpy(d, dat, "csvDelimiter", dl); }
    else yyjson_mut_obj_add_str(d, dat, "csvDelimiter", "auto");
    dl[0] = (char)o->data.csv_out_delimiter;
    yyjson_mut_obj_add_strcpy(d, dat, "csvOutputDelimiter", dl);
    yyjson_mut_obj_add_bool(d, dat, "csvOutputBom", o->data.csv_out_bom != 0);
    yyjson_mut_obj_add_bool(d, dat, "csvHeader", o->data.header != 0);
    yyjson_mut_obj_add_int(d, dat, "jsonIndent", o->data.json_indent);
    yyjson_mut_obj_add_bool(d, dat, "inferTypes", o->data.infer_types != 0);
    if (o->data.sheet_index >= 0) yyjson_mut_obj_add_int(d, dat, "sheet", o->data.sheet_index);
    else yyjson_mut_obj_add_strcpy(d, dat, "sheet", o->data.sheet_name);
    yyjson_mut_obj_add_str(d, txt, "encoding", cv_text_enc_name(o->text.encoding));
    yyjson_mut_obj_add_str(d, txt, "sourceEncoding", o->text.source_encoding == CV_ENC_AUTO ? "auto" : cv_text_enc_name(o->text.source_encoding));
    yyjson_mut_obj_add_str(d, txt, "eol", eol[o->text.eol]);
    yyjson_mut_obj_add_val(d, root, "image", img);
    yyjson_mut_obj_add_val(d, root, "pdf", pdf);
    yyjson_mut_obj_add_val(d, root, "data", dat);
    yyjson_mut_obj_add_val(d, root, "text", txt);
    return root;
}

/* ------------------------------------------------------------- wire JSON */
char *cv_json_dup(yyjson_mut_doc *doc) {
    size_t len;
    char *s = yyjson_mut_write(doc, 0, &len);
    return s; /* allocated with malloc by yyjson default allocator */
}

yyjson_mut_val *cv_fileinfo_json(yyjson_mut_doc *d, const cv_fileinfo *f) {
    yyjson_mut_val *o = yyjson_mut_obj(d), *t = yyjson_mut_arr(d);
    int i;
    yyjson_mut_obj_add_strcpy(d, o, "path", f->path);
    yyjson_mut_obj_add_strcpy(d, o, "name", f->name);
    yyjson_mut_obj_add_strcpy(d, o, "ext", f->ext);
    yyjson_mut_obj_add_uint(d, o, "size", f->size);
    yyjson_mut_obj_add_str(d, o, "kind", f->kind);
    if (f->format) yyjson_mut_obj_add_str(d, o, "detectedFormat", f->format);
    else yyjson_mut_obj_add_null(d, o, "detectedFormat");
    for (i = 0; i < CV_T__COUNT; i++) if (f->targets & CV_TBIT(i)) yyjson_mut_arr_add_str(d, t, cv_target_name((cv_target)i));
    yyjson_mut_obj_add_val(d, o, "targets", t);
    return o;
}

yyjson_mut_val *cv_error_json(yyjson_mut_doc *d, const cv_error *e) {
    yyjson_mut_val *o = yyjson_mut_obj(d), *det = yyjson_mut_obj(d);
    int has = 0;
    char hr[16];
    yyjson_mut_obj_add_str(d, o, "code", cv_code_name(e->code));
    yyjson_mut_obj_add_strcpy(d, o, "message", e->message[0] ? e->message : cv_code_name(e->code));
    if (e->path[0]) { yyjson_mut_obj_add_strcpy(d, det, "path", e->path); has = 1; }
    if (e->field[0]) { yyjson_mut_obj_add_strcpy(d, det, "field", e->field); has = 1; }
    if (e->job_index >= 0) { yyjson_mut_obj_add_int(d, det, "jobIndex", e->job_index); has = 1; }
    if (e->win32) { yyjson_mut_obj_add_uint(d, det, "win32", e->win32); has = 1; }
    if (e->hresult) { snprintf(hr, sizeof hr, "0x%08lX", (unsigned long)e->hresult); yyjson_mut_obj_add_strcpy(d, det, "hresult", hr); has = 1; }
    if (e->exit_code >= 0) { yyjson_mut_obj_add_int(d, det, "exitCode", e->exit_code); has = 1; }
    if (e->log[0]) { yyjson_mut_obj_add_strcpy(d, det, "log", e->log); has = 1; }
    if (has) yyjson_mut_obj_add_val(d, o, "details", det);
    return o;
}

yyjson_mut_val *cv_inspect_json(yyjson_mut_doc *d, const cv_inspect_result *r) {
    yyjson_mut_val *o = yyjson_mut_obj(d), *fa = yyjson_mut_arr(d), *sa = yyjson_mut_arr(d);
    size_t i;
    for (i = 0; i < r->nfiles; i++) yyjson_mut_arr_add_val(fa, cv_fileinfo_json(d, &r->files[i]));
    for (i = 0; i < r->nskipped; i++) {
        yyjson_mut_val *s = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, s, "path", r->skipped[i].path);
        yyjson_mut_obj_add_str(d, s, "reason", cv_code_name(r->skipped[i].reason));
        yyjson_mut_arr_add_val(sa, s);
    }
    yyjson_mut_obj_add_val(d, o, "files", fa);
    yyjson_mut_obj_add_val(d, o, "skipped", sa);
    return o;
}

yyjson_mut_val *cv_jobupdate_json(yyjson_mut_doc *d, const cv_jobupdate *u) {
    yyjson_mut_val *o = yyjson_mut_obj(d), *in = yyjson_mut_arr(d);
    int i;
    yyjson_mut_obj_add_strcpy(d, o, "batchId", u->batch_id);
    yyjson_mut_obj_add_strcpy(d, o, "jobId", u->job_id);
    if (u->watch_rule_id) yyjson_mut_obj_add_strcpy(d, o, "watchRuleId", u->watch_rule_id);
    for (i = 0; i < u->n_inputs; i++) yyjson_mut_arr_add_strcpy(d, in, u->inputs[i]);
    yyjson_mut_obj_add_val(d, o, "inputs", in);
    yyjson_mut_obj_add_str(d, o, "target", cv_target_name(u->target));
    yyjson_mut_obj_add_str(d, o, "state", u->state);
    if (u->progress < 0) yyjson_mut_obj_add_null(d, o, "progress");
    else yyjson_mut_obj_add_real(d, o, "progress", u->progress);
    yyjson_mut_obj_add_str(d, o, "stage", u->stage);
    if (u->output) yyjson_mut_obj_add_strcpy(d, o, "output", u->output);
    if (u->tool) yyjson_mut_obj_add_str(d, o, "tool", u->tool);
    if (u->outputs && u->n_outputs > 0) {
        yyjson_mut_val *oa = yyjson_mut_arr(d);
        for (i = 0; i < u->n_outputs; i++) yyjson_mut_arr_add_strcpy(d, oa, u->outputs[i]);
        yyjson_mut_obj_add_val(d, o, "outputs", oa);
    }
    if (u->err) yyjson_mut_obj_add_val(d, o, "error", cv_error_json(d, u->err));
    if (u->warn && u->warn->n > 0) {
        yyjson_mut_val *w = yyjson_mut_arr(d);
        for (i = 0; i < u->warn->n; i++) yyjson_mut_arr_add_str(d, w, u->warn->ids[i]);
        yyjson_mut_obj_add_val(d, o, "warnings", w);
    }
    return o;
}

char *cv_jobupdate_to_json(const cv_jobupdate *u) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    char *s;
    yyjson_mut_doc_set_root(d, cv_jobupdate_json(d, u));
    s = cv_json_dup(d);
    yyjson_mut_doc_free(d);
    return s;
}

/* Capabilities object shared by the GUI and the CLI. */
yyjson_mut_val *cv_capabilities_json(yyjson_mut_doc *d, const char *lo_configured, int ctx_registered) {
    yyjson_mut_val *o = yyjson_mut_obj(d), *lo = yyjson_mut_obj(d), *dec = yyjson_mut_arr(d), *enc = yyjson_mut_arr(d), *cm = yyjson_mut_obj(d);
    cv_lo_info li; int heic = 0, avif = 0, i;
    static const char *fixed[] = {"png", "jpg", "webp", "bmp", "gif", "tiff", "ico"};
    cv_lo_probe(lo_configured, &li);
    yyjson_mut_obj_add_bool(d, lo, "available", li.available != 0);
    if (li.available) yyjson_mut_obj_add_strcpy(d, lo, "path", li.path); else yyjson_mut_obj_add_null(d, lo, "path");
    if (li.available && li.version[0]) yyjson_mut_obj_add_strcpy(d, lo, "version", li.version); else yyjson_mut_obj_add_null(d, lo, "version");
    cv_probe_decoders(&heic, &avif);
    for (i = 0; i < 7; i++) { yyjson_mut_arr_add_str(d, dec, fixed[i]); yyjson_mut_arr_add_str(d, enc, fixed[i]); }
    if (heic) yyjson_mut_arr_add_str(d, dec, "heic");
    if (avif) yyjson_mut_arr_add_str(d, dec, "avif");
    yyjson_mut_arr_add_str(d, enc, "pdf");
    yyjson_mut_obj_add_bool(d, cm, "registered", ctx_registered != 0);
    yyjson_mut_obj_add_val(d, o, "libreoffice", lo);
    yyjson_mut_obj_add_val(d, o, "imageDecode", dec);
    yyjson_mut_obj_add_val(d, o, "imageEncode", enc);
    yyjson_mut_obj_add_val(d, o, "contextMenu", cm);
    return o;
}
