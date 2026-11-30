/* PDF tools - cv_pdf_run: page assembly, crop, overlays, OCR orchestration and outputs (docs/pdf-tools.md). */
#include "pdf_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TOTAL_SELS 1000000
#define OCR_MAX_PAGES 2000

typedef struct { int doc, page, rotate; } sel_t;

typedef struct {
    const cv_pdf_op *op;
    const cv_outspec *out;
    const cv_pdf_services *svc;
    cv_ctx *ctx;
    pdf_doc *docs;
    int ndocs;
    char *dir;
    int structure_lost_candidate;
} run_t;

static cv_code oom(cv_error *err) { return cv_fail(err, CV_E_INTERNAL, "out of memory"); }

static cv_code cancelled(cv_error *err) { return cv_fail(err, CV_E_CANCELLED, "cancelled"); }

static cv_code index_err(cv_error *err, const char *what, const char *fmt, int i) {
    char f[64];
    _snprintf(f, sizeof f - 1, fmt, i); f[sizeof f - 1] = 0;
    cv_fail(err, CV_E_INVALID_REQUEST, "%s: %s", f, what);
    strncpy(err->field, f, sizeof err->field - 1);
    return CV_E_INVALID_REQUEST;
}

/* ------------------------------------------------------------------ names */
static char *sanitize_name(const char *in) {
    size_t n = strlen(in), i, k = 0; char *o = (char *)malloc(n + 8);
    static const char *const reserved[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
                                           "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    if (!o) return NULL;
    for (i = 0; i < n && k < 200; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || strchr("<>:\"/\\|?*", c)) c = '_';
        o[k++] = (char)c;
    }
    /* do not cut a UTF-8 sequence in half */
    if (i < n) while (k > 0 && ((unsigned char)o[k] & 0xC0) == 0x80 && k > 1) k--;
    o[k] = 0;
    if (k >= 4 && !_stricmp(o + k - 4, ".pdf")) o[k -= 4] = 0;
    while (k > 0 && (o[k - 1] == '.' || o[k - 1] == ' ')) o[--k] = 0;
    if (!k) { free(o); return NULL; }
    for (i = 0; i < sizeof reserved / sizeof reserved[0]; i++)
        if (!_stricmp(o, reserved[i])) { o[k++] = '_'; o[k] = 0; break; }
    return o;
}

static char *join_name(const char *stem, const char *suffix) {
    size_t n = strlen(stem) + strlen(suffix) + 2; char *r = (char *)malloc(n);
    if (r) _snprintf(r, n - 1, "%s%s", stem, suffix), r[n - 1] = 0;
    return r;
}

static char *fmt_name(const char *fmt, const char *stem, int n) {
    size_t cap = strlen(fmt) + strlen(stem) + 32; char *r = (char *)malloc(cap);
    if (r) _snprintf(r, cap - 1, fmt, stem, n), r[cap - 1] = 0;
    return r;
}

/* -------------------------------------------------------------- documents */
static void close_all(run_t *r) {
    int i;
    for (i = 0; i < r->ndocs; i++) pdf_doc_close(&r->docs[i]);
    free(r->docs); r->docs = NULL; r->ndocs = 0;
}

static cv_code open_all(run_t *r, cv_error *err) {
    int i, n = r->op->n_inputs; cv_code rc;
    r->docs = (pdf_doc *)calloc((size_t)n, sizeof(pdf_doc));
    if (!r->docs) return oom(err);
    r->ndocs = 0;
    for (i = 0; i < n; i++) {
        if (cv_cancelled(r->ctx)) return cancelled(err);
        cv_progress(r->ctx, 0.15 * (double)i / (double)n, "read");
        rc = pdf_doc_open(r->op->inputs[i], &r->docs[i], err);
        if (rc != CV_OK) return rc;
        r->ndocs = i + 1;
        if (r->docs[i].repaired) cv_warn(&r->ctx->warn, "pdf_repaired");
    }
    cv_progress(r->ctx, 0.15, "read");
    return CV_OK;
}

static cv_code check_pages_in_range(const int *pages, int n, int npages, const char *fmt, cv_error *err) {
    int i;
    for (i = 0; i < n; i++)
        if (pages[i] < 0 || pages[i] >= npages) return index_err(err, "page does not exist in the document", fmt, i);
    return CV_OK;
}

/* ----------------------------------------------------------------- writing */
static cv_code write_qpdf(qpdf_data q, const wchar_t *path_w, const char *min_version, cv_error *err) {
    const wchar_t *s = path_w; char *u; QPDF_ERROR_CODE rc;
    if (!wcsncmp(s, L"\\\\?\\", 4) && wcslen(s) < 250) s += 4;
    u = cv_w_to_utf8(s);
    if (!u) return oom(err);
    rc = qpdf_init_write(q, u);
    free(u);
    if ((rc & QPDF_ERRORS) || qpdf_has_error(q)) return pdf_qpdf_fail(q, err, CV_E_IO_ERROR, "cannot create the output PDF");
    qpdf_set_object_stream_mode(q, qpdf_o_preserve);
    qpdf_set_stream_data_mode(q, qpdf_s_preserve);
    qpdf_set_preserve_encryption(q, QPDF_FALSE);
    if (min_version && min_version[0]) qpdf_set_minimum_pdf_version(q, min_version);
    rc = qpdf_write(q);
    if ((rc & QPDF_ERRORS) || qpdf_has_error(q)) return pdf_qpdf_fail(q, err, CV_E_ENCODE_FAILED, "cannot write the output PDF");
    pdf_drain_warnings(q);
    return CV_OK;
}

/* -------------------------------------------------------------- assembly */
static qpdf_oh page_shallow_copy(qpdf_data q, qpdf_oh page) {
    qpdf_oh nd = qpdf_oh_new_dictionary(q), ind; char **keys; int n = pdf_dict_keys(q, page, &keys, 4096), i;
    for (i = 0; i < n; i++) {
        qpdf_oh v;
        if (!strcmp(keys[i], "/Parent")) continue;
        v = qpdf_oh_get_key(q, page, keys[i]);
        qpdf_oh_replace_key(q, nd, keys[i], v);
        qpdf_oh_release(q, v);
    }
    pdf_keys_free(keys, n);
    ind = qpdf_make_indirect_object(q, nd);
    qpdf_oh_release(q, nd);
    return ind;
}

/* Builds a new document out of the selected pages. */
static cv_code build_doc(run_t *r, const sel_t *sel, int n, double p0, double p1, qpdf_data *outq, char *minver, size_t minver_cap,
                         cv_error *err) {
    qpdf_data o = qpdf_init(); int i; cv_code rc = CV_OK;
    *outq = NULL;
    if (!o) return cv_fail(err, CV_E_INTERNAL, "cannot initialise qpdf");
    qpdf_silence_errors(o);
    qpdf_set_suppress_warnings(o, QPDF_TRUE);
    if ((qpdf_empty_pdf(o) & QPDF_ERRORS) || qpdf_has_error(o)) { rc = pdf_qpdf_fail(o, err, CV_E_INTERNAL, "cannot create a PDF"); goto fail; }
    for (i = 0; i < n; i++) {
        pdf_doc *sd = &r->docs[sel[i].doc]; qpdf_oh pg, ind, np; QPDF_ERROR_CODE qr;
        if (cv_cancelled(r->ctx)) { rc = cancelled(err); goto fail; }
        if ((i & 15) == 0) cv_progress(r->ctx, p0 + (p1 - p0) * (double)i / (double)(n ? n : 1), "process");
        pg = qpdf_get_page_n(sd->q, (size_t)sel[i].page);
        if (qpdf_has_error(sd->q) || !qpdf_oh_is_dictionary(sd->q, pg)) { rc = pdf_qpdf_fail(sd->q, err, CV_E_DECODE_FAILED, "cannot read a page"); goto fail; }
        ind = page_shallow_copy(sd->q, pg);
        qr = qpdf_add_page(o, sd->q, ind, QPDF_FALSE);
        qpdf_oh_release(sd->q, ind); qpdf_oh_release(sd->q, pg);
        if ((qr & QPDF_ERRORS) || qpdf_has_error(o)) { rc = pdf_qpdf_fail(o, err, CV_E_DECODE_FAILED, "cannot copy a page"); goto fail; }
        if (sel[i].rotate) {
            pdf_vbox vb;
            np = qpdf_get_page_n(o, (size_t)i);
            pdf_page_geom(o, np, &vb, NULL);
            qpdf_oh_replace_key(o, np, "/Rotate", qpdf_oh_new_integer(o, (vb.rot + sel[i].rotate) % 360));
            qpdf_oh_release(o, np);
        }
        if ((i & 63) == 63) pdf_drain_warnings(o);
    }
    pdf_drain_warnings(o);
    for (i = 0; i < r->ndocs; i++) {
        const char *v = qpdf_get_pdf_version(r->docs[i].q);
        if (v && strlen(v) < minver_cap && strcmp(v, minver) > 0) strcpy(minver, v);
        if (r->docs[i].has_structure) cv_warn(&r->ctx->warn, "pdf_structure_lost");
    }
    *outq = o;
    return CV_OK;
fail:
    qpdf_cleanup(&o);
    return rc;
}

/* ------------------------------------------------------------ tool: pages */
static cv_code produce_merge(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    long long total = 0; int d, p, k = 0; sel_t *sel; cv_code rc;
    for (d = 0; d < r->ndocs; d++) total += r->docs[d].npages;
    if (total > CV_PDF_MAX_PAGES) return cv_fail(err, CV_E_LIMIT_EXCEEDED, "the result would have more than %d pages", CV_PDF_MAX_PAGES);
    sel = (sel_t *)malloc((size_t)total * sizeof(sel_t));
    if (!sel) return oom(err);
    for (d = 0; d < r->ndocs; d++) for (p = 0; p < r->docs[d].npages; p++) { sel[k].doc = d; sel[k].page = p; sel[k].rotate = 0; k++; }
    rc = build_doc(r, sel, k, 0.15, 0.85, q, minver, mvc, err);
    free(sel);
    *owned = 1;
    return rc;
}

static cv_code produce_organize(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; sel_t *sel; int i; cv_code rc;
    sel = (sel_t *)malloc((size_t)op->n_org * sizeof(sel_t));
    if (!sel) return oom(err);
    for (i = 0; i < op->n_org; i++) {
        if (op->org[i].page >= r->docs[op->org[i].file].npages) { free(sel); return index_err(err, "page does not exist in that file", "op.pages[%d].page", i); }
        sel[i].doc = op->org[i].file; sel[i].page = op->org[i].page; sel[i].rotate = op->org[i].rotate;
    }
    rc = build_doc(r, sel, op->n_org, 0.15, 0.85, q, minver, mvc, err);
    free(sel);
    *owned = 1;
    return rc;
}

static cv_code produce_extract(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; sel_t *sel; int i; cv_code rc;
    if ((rc = check_pages_in_range(op->pages, op->n_pages, r->docs[0].npages, "op.pages[%d]", err)) != CV_OK) return rc;
    sel = (sel_t *)malloc((size_t)op->n_pages * sizeof(sel_t));
    if (!sel) return oom(err);
    for (i = 0; i < op->n_pages; i++) { sel[i].doc = 0; sel[i].page = op->pages[i]; sel[i].rotate = 0; }
    rc = build_doc(r, sel, op->n_pages, 0.15, 0.85, q, minver, mvc, err);
    free(sel);
    *owned = 1;
    return rc;
}

static cv_code produce_remove(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; unsigned char *mark; int i, removed = 0; cv_code rc;
    (void)minver; (void)mvc;
    if ((rc = check_pages_in_range(op->pages, op->n_pages, d->npages, "op.pages[%d]", err)) != CV_OK) return rc;
    mark = (unsigned char *)calloc((size_t)d->npages, 1);
    if (!mark) return oom(err);
    for (i = 0; i < op->n_pages; i++) if (!mark[op->pages[i]]) { mark[op->pages[i]] = 1; removed++; }
    if (removed >= d->npages) { free(mark); cv_fail(err, CV_E_INVALID_REQUEST, "op.pages: cannot remove every page"); strcpy(err->field, "op.pages"); return CV_E_INVALID_REQUEST; }
    for (i = d->npages - 1; i >= 0; i--) {
        if (!mark[i]) continue;
        {
            qpdf_oh pg = qpdf_get_page_n(d->q, (size_t)i); QPDF_ERROR_CODE qr;
            if (cv_cancelled(r->ctx)) { free(mark); return cancelled(err); }
            qr = qpdf_remove_page(d->q, pg);
            qpdf_oh_release(d->q, pg);
            if ((qr & QPDF_ERRORS) || qpdf_has_error(d->q)) { free(mark); return pdf_qpdf_fail(d->q, err, CV_E_DECODE_FAILED, "cannot remove a page"); }
        }
    }
    free(mark);
    cv_progress(r->ctx, 0.8, "process");
    *q = d->q; *owned = 0;
    return CV_OK;
}

static cv_code produce_rotate(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; int *add, i; cv_code rc = CV_OK;
    (void)minver; (void)mvc;
    add = (int *)calloc((size_t)d->npages, sizeof(int));
    if (!add) return oom(err);
    for (i = 0; i < op->n_rots; i++) {
        if (op->rots[i].page >= d->npages) { free(add); return index_err(err, "page does not exist in the document", "op.rotations[%d].page", i); }
        add[op->rots[i].page] = (add[op->rots[i].page] + op->rots[i].angle) % 360;
    }
    for (i = 0; i < d->npages; i++) {
        qpdf_oh pg; pdf_vbox vb;
        if (!add[i]) continue;
        if (cv_cancelled(r->ctx)) { rc = cancelled(err); break; }
        pg = qpdf_get_page_n(d->q, (size_t)i);
        pdf_page_geom(d->q, pg, &vb, NULL);
        qpdf_oh_replace_key(d->q, pg, "/Rotate", qpdf_oh_new_integer(d->q, (vb.rot + add[i]) % 360));
        qpdf_oh_release(d->q, pg);
    }
    free(add);
    if (rc != CV_OK) return rc;
    if (qpdf_has_error(d->q)) return pdf_qpdf_fail(d->q, err, CV_E_DECODE_FAILED, "cannot rotate pages");
    cv_progress(r->ctx, 0.8, "process");
    *q = d->q; *owned = 0;
    return CV_OK;
}

/* ------------------------------------------------------------- tool: crop */
static double r3(double v) { return floor(v * 1000.0 + 0.5) / 1000.0; }

static void drop_box_if_outside(qpdf_data q, qpdf_oh pg, const char *key, const double c[4]) {
    double b[4];
    if (!qpdf_oh_has_key(q, pg, key)) return;
    if (!pdf_read_box(q, pg, key, b) || b[0] < c[0] - 0.01 || b[1] < c[1] - 0.01 || b[2] > c[2] + 0.01 || b[3] > c[3] + 0.01)
        qpdf_oh_remove_key(q, pg, key);
}

static cv_code produce_crop(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; int i, cnt; cv_code rc;
    (void)minver; (void)mvc;
    if (op->has_pages && (rc = check_pages_in_range(op->pages, op->n_pages, d->npages, "op.pages[%d]", err)) != CV_OK) return rc;
    cnt = op->has_pages ? op->n_pages : d->npages;
    for (i = 0; i < cnt; i++) {
        int pi = op->has_pages ? op->pages[i] : i; qpdf_oh pg; pdf_vbox vb; double Wd, Hd, x0, y0, x1, y1, X0, Y0, X1, Y1, c[4], arr[4];
        qpdf_oh a; int k;
        if (cv_cancelled(r->ctx)) return cancelled(err);
        pg = qpdf_get_page_n(d->q, (size_t)pi);
        pdf_page_geom(d->q, pg, &vb, NULL);
        pdf_vbox_display_size(&vb, &Wd, &Hd);
        x0 = op->box[0] * Wd; y0 = op->box[1] * Hd; x1 = x0 + op->box[2] * Wd; y1 = y0 + op->box[3] * Hd;
        pdf_display_to_user(&vb, x0, y0, &X0, &Y0);
        pdf_display_to_user(&vb, x1, y1, &X1, &Y1);
        c[0] = r3(X0 < X1 ? X0 : X1); c[2] = r3(X0 < X1 ? X1 : X0);
        c[1] = r3(Y0 < Y1 ? Y0 : Y1); c[3] = r3(Y0 < Y1 ? Y1 : Y0);
        if (c[0] < vb.llx) c[0] = vb.llx;
        if (c[1] < vb.lly) c[1] = vb.lly;
        if (c[2] > vb.urx) c[2] = vb.urx;
        if (c[3] > vb.ury) c[3] = vb.ury;
        memcpy(arr, c, sizeof arr);
        a = qpdf_oh_new_array(d->q);
        for (k = 0; k < 4; k++) qpdf_oh_append_item(d->q, a, pdf_new_num(d->q, arr[k]));
        qpdf_oh_replace_key(d->q, pg, "/CropBox", a);
        drop_box_if_outside(d->q, pg, "/TrimBox", c);
        drop_box_if_outside(d->q, pg, "/ArtBox", c);
        drop_box_if_outside(d->q, pg, "/BleedBox", c);
        qpdf_oh_release(d->q, pg);
        if ((i & 31) == 0) cv_progress(r->ctx, 0.15 + 0.7 * (double)i / (double)cnt, "process");
    }
    if (qpdf_has_error(d->q)) return pdf_qpdf_fail(d->q, err, CV_E_DECODE_FAILED, "cannot crop pages");
    *q = d->q; *owned = 0;
    return CV_OK;
}

/* ------------------------------------------------------- tool: pageNumbers */
static int format_number_text(const char *fmt, int n, int total, char *out, size_t cap) {
    size_t k = 0; const char *p = fmt;
    while (*p && k + 24 < cap) {
        if (!strncmp(p, "{n}", 3)) { k += (size_t)_snprintf(out + k, cap - k - 1, "%d", n); p += 3; }
        else if (!strncmp(p, "{total}", 7)) { k += (size_t)_snprintf(out + k, cap - k - 1, "%d", total); p += 7; }
        else out[k++] = *p++;
    }
    out[k] = 0;
    return (int)k;
}

static cv_code produce_pagenumbers(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; int cnt, k; cv_code rc; pdf_edit_doc ed;
    (void)minver; (void)mvc;
    if (op->has_pages && (rc = check_pages_in_range(op->pages, op->n_pages, d->npages, "op.pages[%d]", err)) != CV_OK) return rc;
    cnt = op->has_pages ? op->n_pages : d->npages;
    pdf_edit_doc_init(&ed, d->q, &r->ctx->warn, r->ctx);
    for (k = 0; k < cnt; k++) {
        int pi = op->has_pages ? op->pages[k] : k; qpdf_oh pg; pdf_page_edit pe; char txt[1100]; int tl, rep = 0;
        uint8_t *cp; size_t cn; double w, x, base, W, H;
        if (cv_cancelled(r->ctx)) { pdf_edit_doc_free(&ed); return cancelled(err); }
        if ((k & 7) == 0) cv_progress(r->ctx, 0.15 + 0.7 * (double)k / (double)cnt, "process");
        tl = format_number_text(op->format, op->start_at + k, op->start_at + cnt - 1, txt, sizeof txt);
        cp = pdf_utf8_to_cp1252(txt, (size_t)tl, &cn, &rep);
        if (!cp) { pdf_edit_doc_free(&ed); return oom(err); }
        if (rep) cv_warn(&r->ctx->warn, "pdf_text_replaced");
        pg = qpdf_get_page_n(d->q, (size_t)pi);
        if ((rc = pdf_page_begin(&pe, &ed, pg, err)) != CV_OK) { free(cp); pdf_edit_doc_free(&ed); return rc; }
        W = pe.disp_w; H = pe.disp_h;
        w = pdf_helv_text_width(cp, cn, op->size);
        switch (op->position) {
        case PDF_POS_TL: case PDF_POS_BL: x = op->margin; break;
        case PDF_POS_TC: case PDF_POS_BC: x = (W - w) / 2.0; break;
        default: x = W - op->margin - w; break;
        }
        base = op->position <= PDF_POS_TR ? op->margin + 0.905 * op->size : H - op->margin - 0.212 * op->size;
        rc = pdf_page_add_text(&pe, PDF_FONT_HELVETICA, 0, 0, op->size, op->color, 1.0, x, base, cp, cn, err);
        free(cp);
        if (rc == CV_OK) rc = pdf_page_finish(&pe, err); else pdf_page_abort(&pe);
        qpdf_oh_release(d->q, pg);
        if (rc != CV_OK) { pdf_edit_doc_free(&ed); return rc; }
    }
    pdf_edit_doc_free(&ed);
    *q = d->q; *owned = 0;
    return CV_OK;
}

/* ------------------------------------------------------------- tool: edit */
static cv_code produce_edit(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; int i, *cnt, *start, *ord, pages_done = 0, pages_total = 0; cv_code rc = CV_OK;
    pdf_edit_doc ed;
    (void)mvc;
    for (i = 0; i < op->n_items; i++)
        if (op->items[i].page >= d->npages) return index_err(err, "page does not exist in the document", "op.items[%d].page", i);
    cnt = (int *)calloc((size_t)d->npages + 1, sizeof(int));
    start = (int *)calloc((size_t)d->npages + 1, sizeof(int));
    ord = (int *)malloc((size_t)op->n_items * sizeof(int));
    if (!cnt || !start || !ord) { free(cnt); free(start); free(ord); return oom(err); }
    for (i = 0; i < op->n_items; i++) cnt[op->items[i].page]++;
    for (i = 0; i < d->npages; i++) { start[i + 1] = start[i] + cnt[i]; if (cnt[i]) pages_total++; cnt[i] = 0; }
    for (i = 0; i < op->n_items; i++) { int p = op->items[i].page; ord[start[p] + cnt[p]++] = i; }
    pdf_edit_doc_init(&ed, d->q, &r->ctx->warn, r->ctx);
    for (i = 0; i < d->npages && rc == CV_OK; i++) {
        pdf_page_edit pe; qpdf_oh pg; int k;
        if (start[i + 1] == start[i]) continue;
        if (cv_cancelled(r->ctx)) { rc = cancelled(err); break; }
        cv_progress(r->ctx, 0.15 + 0.7 * (double)pages_done / (double)(pages_total ? pages_total : 1), "process");
        pg = qpdf_get_page_n(d->q, (size_t)i);
        if ((rc = pdf_page_begin(&pe, &ed, pg, err)) != CV_OK) { qpdf_oh_release(d->q, pg); break; }
        for (k = start[i]; k < start[i + 1] && rc == CV_OK; k++) rc = pdf_page_add_item(&pe, &op->items[ord[k]], err);
        if (rc == CV_OK) rc = pdf_page_finish(&pe, err); else pdf_page_abort(&pe);
        qpdf_oh_release(d->q, pg);
        pages_done++;
    }
    pdf_edit_doc_free(&ed);
    free(cnt); free(start); free(ord);
    if (rc != CV_OK) return rc;
    if (strcmp(qpdf_get_pdf_version(d->q), "1.4") < 0) strcpy(minver, "1.4");
    *q = d->q; *owned = 0;
    return CV_OK;
}

/* -------------------------------------------------------------- tool: ocr */
static cv_code produce_ocr(run_t *r, qpdf_data *q, int *owned, char *minver, size_t mvc, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; int i, todo = 0, done = 0; cv_code rc = CV_OK; pdf_edit_doc ed;
    unsigned char *doit; pdf_page_edit pe;
    (void)minver; (void)mvc;
    if (!r->svc || !r->svc->render_bgra || !r->svc->ocr) return cv_fail(err, CV_E_OCR_UNAVAILABLE, "OCR is not available");
    doit = (unsigned char *)calloc((size_t)d->npages, 1);
    if (!doit) return oom(err);
    for (i = 0; i < d->npages; i++) {
        qpdf_oh pg = qpdf_get_page_n(d->q, (size_t)i); pdf_vbox vb; int ht = 0;
        pdf_page_geom(d->q, pg, &vb, &ht);
        qpdf_oh_release(d->q, pg);
        if (op->skip_text && ht) continue;
        doit[i] = 1; todo++;
    }
    if (todo > OCR_MAX_PAGES) { free(doit); return cv_fail(err, CV_E_LIMIT_EXCEEDED, "OCR is limited to %d pages per job", OCR_MAX_PAGES); }
    if (todo == 0) { cv_warn(&r->ctx->warn, "ocr_nothing_to_do"); free(doit); *q = d->q; *owned = 0; return CV_OK; }
    pdf_edit_doc_init(&ed, d->q, &r->ctx->warn, r->ctx);
    for (i = 0; i < d->npages && rc == CV_OK; i++) {
        qpdf_oh pg; pdf_vbox vb; double Wd, Hd, sx, sy; int wpx, w = 0, h = 0; uint8_t *bgra = NULL; cv_ocr_result res; size_t k;
        if (!doit[i]) continue;
        if (cv_cancelled(r->ctx)) { rc = cancelled(err); break; }
        pg = qpdf_get_page_n(d->q, (size_t)i);
        pdf_page_geom(d->q, pg, &vb, NULL);
        pdf_vbox_display_size(&vb, &Wd, &Hd);
        /* ~300 DPI, longest side within [1000, 10000] px (upper bound wins) */
        {
            double wpxd = Wd / 72.0 * 300.0, longest;
            if (wpxd < 1000.0) wpxd = 1000.0;
            longest = Wd >= Hd ? wpxd : wpxd * Hd / Wd;
            if (longest > 10000.0) wpxd *= 10000.0 / longest;
            if (wpxd < 16.0) wpxd = 16.0;
            wpx = (int)floor(wpxd + 0.5);
        }
        cv_progress(r->ctx, 0.15 + 0.7 * (double)done / (double)todo, "render");
        rc = r->svc->render_bgra(r->svc->user, d->path, i, wpx, &bgra, &w, &h, err);
        if (rc != CV_OK) { qpdf_oh_release(d->q, pg); break; }
        if (cv_cancelled(r->ctx)) { free(bgra); qpdf_oh_release(d->q, pg); rc = cancelled(err); break; }
        cv_progress(r->ctx, 0.15 + 0.7 * ((double)done + 0.5) / (double)todo, "ocr");
        memset(&res, 0, sizeof res);
        rc = r->svc->ocr(r->svc->user, bgra, w, h, op->language, &res, err);
        free(bgra);
        if (rc != CV_OK) { cv_ocr_result_free(&res); qpdf_oh_release(d->q, pg); break; }
        if (w <= 0 || h <= 0) { cv_ocr_result_free(&res); qpdf_oh_release(d->q, pg); rc = cv_fail(err, CV_E_INTERNAL, "empty render"); break; }
        sx = Wd / (double)w; sy = Hd / (double)h;
        if (res.n > 0) {
            rc = pdf_page_begin(&pe, &ed, pg, err);
            k = 0;
            while (rc == CV_OK && k < res.n) {
                size_t e = k + 1; int cnt, j; pdf_ocr_box *bx;
                while (e < res.n && res.words[e].line == res.words[k].line) e++;
                cnt = (int)(e - k);
                bx = (pdf_ocr_box *)malloc((size_t)cnt * sizeof(pdf_ocr_box));
                if (!bx) { rc = oom(err); break; }
                for (j = 0; j < cnt; j++) {
                    const cv_ocr_word *wd = &res.words[k + (size_t)j];
                    bx[j].x = (double)wd->x * sx; bx[j].y = (double)wd->y * sy; bx[j].w = (double)wd->w * sx; bx[j].h = (double)wd->h * sy;
                    bx[j].text = wd->text;
                }
                rc = pdf_page_add_ocr_line(&pe, bx, cnt, err);
                free(bx);
                k = e;
            }
            if (rc == CV_OK) rc = pdf_page_finish(&pe, err); else pdf_page_abort(&pe);
        }
        cv_ocr_result_free(&res);
        qpdf_oh_release(d->q, pg);
        done++;
    }
    pdf_edit_doc_free(&ed);
    free(doit);
    if (rc != CV_OK) return rc;
    *q = d->q; *owned = 0;
    return CV_OK;
}

/* ------------------------------------------------------- single-file runs */
typedef cv_code (*produce_fn)(run_t *, qpdf_data *, int *, char *, size_t, cv_error *);

static cv_code add_output(cv_pdf_outputs *o, const char *path) {
    char **nf = (char **)realloc(o->files, (size_t)(o->n_files + 1) * sizeof(char *));
    if (!nf) return CV_E_INTERNAL;
    o->files = nf;
    o->files[o->n_files] = _strdup(path);
    if (!o->files[o->n_files]) return CV_E_INTERNAL;
    o->n_files++;
    return CV_OK;
}

static cv_code run_single(run_t *r, produce_fn fn, const char *suffix, cv_pdf_outputs *outputs, int *skipped, cv_error *err) {
    const cv_pdf_op *op = r->op; cv_outfile of; char *stem = NULL, *first = NULL; int skip = 0, owned = 0; cv_code rc;
    qpdf_data q = NULL; char minver[16]; int have_of = 0;
    strcpy(minver, "1.3");
    if (op->output_name && (op->tool == PDF_T_MERGE || op->tool == PDF_T_ORGANIZE)) {
        char *s = sanitize_name(op->output_name);
        if (s) stem = s;
    }
    if (!stem) {
        first = cv_stem(op->inputs[0]);
        stem = join_name(first ? first : "documento", suffix);
        free(first);
    }
    if (!stem) return oom(err);
    rc = cv_outfile_begin(&of, r->dir, stem, "pdf", r->out->conflict, op->input_ptrs, op->n_inputs, &skip, err);
    free(stem);
    if (rc != CV_OK) return rc;
    if (skip) { cv_outfile_free(&of); *skipped = 1; return CV_OK; }
    have_of = 1;
    rc = fn(r, &q, &owned, minver, sizeof minver, err);
    if (rc == CV_OK && cv_cancelled(r->ctx)) rc = cancelled(err);
    if (rc == CV_OK) {
        cv_progress(r->ctx, 0.9, "write");
        rc = write_qpdf(q, of.tmp_w, minver, err);
        if (rc == CV_OK && cv_cancelled(r->ctx)) rc = cancelled(err);
    }
    if (owned && q) qpdf_cleanup(&q);
    if (rc == CV_OK) rc = cv_outfile_commit(&of, err);
    if (rc != CV_OK) { if (have_of) cv_outfile_abort(&of); }
    else {
        outputs->primary = _strdup(of.final_utf8);
        if (!outputs->primary || add_output(outputs, of.final_utf8) != CV_OK) rc = oom(err);
    }
    cv_outfile_free(&of);
    return rc;
}

/* --------------------------------------------------------- folder outputs */
static int path_exists_w(const wchar_t *w, int *is_dir) {
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES) return 0;
    if (is_dir) *is_dir = (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return 1;
}

static char *path_join(const char *dir, const char *name) {
    size_t n = strlen(dir) + strlen(name) + 2; char *r = (char *)malloc(n);
    if (r) _snprintf(r, n - 1, "%s\\%s", dir, name), r[n - 1] = 0;
    return r;
}

static void remove_tree_utf8(const char *dir) {
    wchar_t *w = cv_wpath(dir);
    if (w) { cv_remove_tree(w); free(w); }
}

static cv_code commit_folder(const char *tmpdir, const char *dir, const char *name, int conflict, const cv_pdf_op *op,
                             char **fnames, int nfn, cv_pdf_outputs *outputs, cv_error *err) {
    int n; char *final = NULL; cv_code rc = CV_OK;
    for (n = 0; n < 100000; n++) {
        char cand_name[400]; char *cand; wchar_t *wc, *wt; int isdir = 0, ex;
        if (n == 0) _snprintf(cand_name, sizeof cand_name - 1, "%s", name); else _snprintf(cand_name, sizeof cand_name - 1, "%s (%d)", name, n);
        cand_name[sizeof cand_name - 1] = 0;
        cand = path_join(dir, cand_name);
        if (!cand) return oom(err);
        wc = cv_wpath(cand); wt = cv_wpath(tmpdir);
        if (!wc || !wt) { free(cand); free(wc); free(wt); return oom(err); }
        ex = path_exists_w(wc, &isdir);
        if (!ex) {
            if (MoveFileExW(wt, wc, 0)) { final = cand; free(wc); free(wt); break; }
            if (!path_exists_w(wc, NULL)) {
                rc = cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), cand, "cannot move the output folder into place");
                free(cand); free(wc); free(wt); return rc;
            }
        } else if (conflict == 1 && n == 0 && isdir) {
            int i, clash = 0;
            for (i = 0; i < nfn && !clash; i++) {
                char *fp = path_join(cand, fnames[i]);
                int j;
                for (j = 0; fp && j < op->n_inputs; j++) if (cv_path_equal(fp, op->inputs[j])) clash = 1;
                free(fp);
            }
            if (!clash) {
                for (i = 0; i < nfn && rc == CV_OK; i++) {
                    char *src = path_join(tmpdir, fnames[i]), *dst = path_join(cand, fnames[i]);
                    wchar_t *ws = src ? cv_wpath(src) : NULL, *wd = dst ? cv_wpath(dst) : NULL;
                    if (!ws || !wd) rc = oom(err);
                    else if (!MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
                        rc = cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), dst, "cannot replace an existing output file");
                    free(src); free(dst); free(ws); free(wd);
                }
                if (rc != CV_OK) { free(cand); free(wc); free(wt); return rc; }
                cv_remove_tree(wt);
                final = cand; free(wc); free(wt); break;
            }
        }
        free(cand); free(wc); free(wt);
    }
    if (!final) return cv_fail(err, CV_E_IO_ERROR, "no free output folder name");
    if (cv_reserve_hook) cv_reserve_hook(final);
    outputs->primary = final;
    {
        int i;
        for (i = 0; i < nfn; i++) {
            char *fp = path_join(final, fnames[i]);
            if (!fp || add_output(outputs, fp) != CV_OK) { free(fp); return oom(err); }
            free(fp);
        }
    }
    return CV_OK;
}

/* Parts: part p covers sel[ps[p] .. ps[p+1]). */
static cv_code run_parts(run_t *r, const char *folder_name, const sel_t *sel, const int *ps, int nparts, char **fnames,
                         cv_pdf_outputs *outputs, int *skipped, cv_error *err) {
    const cv_pdf_op *op = r->op; char tmpname[96], *tmpdir = NULL, *finalcheck; wchar_t *wf; int p, exists, isdir = 0; cv_code rc = CV_OK;
    char minver[16];
    static LONG counter;
    strcpy(minver, "1.3");
    /* skip policy: the folder name is taken */
    finalcheck = path_join(r->dir, folder_name);
    if (!finalcheck) return oom(err);
    wf = cv_wpath(finalcheck);
    exists = wf ? path_exists_w(wf, &isdir) : 0;
    free(wf); free(finalcheck);
    if (exists && r->out->conflict == 2) { *skipped = 1; return CV_OK; }
    if ((rc = cv_ensure_dir(r->dir, err)) != CV_OK) return rc;
    _snprintf(tmpname, sizeof tmpname - 1, ".c-onv-tmp-%lu-%lu-%ld", (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount(),
              (long)InterlockedIncrement(&counter));
    tmpname[sizeof tmpname - 1] = 0;
    tmpdir = path_join(r->dir, tmpname);
    if (!tmpdir) return oom(err);
    if ((rc = cv_ensure_dir(tmpdir, err)) != CV_OK) { free(tmpdir); return rc; }
    for (p = 0; p < nparts && rc == CV_OK; p++) {
        qpdf_data q = NULL; char *fp; wchar_t *wfp;
        if (cv_cancelled(r->ctx)) { rc = cancelled(err); break; }
        cv_progress(r->ctx, 0.15 + 0.8 * (double)p / (double)nparts, "process");
        rc = build_doc(r, sel + ps[p], ps[p + 1] - ps[p], 0.15 + 0.8 * (double)p / (double)nparts, 0.15 + 0.8 * (double)(p + 1) / (double)nparts, &q, minver, sizeof minver, err);
        if (rc != CV_OK) break;
        fp = path_join(tmpdir, fnames[p]);
        wfp = fp ? cv_wpath(fp) : NULL;
        if (!wfp) rc = oom(err);
        else rc = write_qpdf(q, wfp, minver, err);
        free(fp); free(wfp);
        qpdf_cleanup(&q);
    }
    if (rc == CV_OK && cv_cancelled(r->ctx)) rc = cancelled(err);
    if (rc == CV_OK) {
        cv_progress(r->ctx, 0.97, "write");
        rc = commit_folder(tmpdir, r->dir, folder_name, r->out->conflict, op, fnames, nparts, outputs, err);
    }
    if (rc != CV_OK) remove_tree_utf8(tmpdir);
    free(tmpdir);
    return rc;
}

static void free_names(char **n, int cnt) {
    int i;
    if (!n) return;
    for (i = 0; i < cnt; i++) free(n[i]);
    free(n);
}

static cv_code run_split(run_t *r, cv_pdf_outputs *outputs, int *skipped, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; sel_t *sel = NULL; int *ps = NULL; char **names = NULL, *stem = NULL, *folder = NULL;
    int nparts = 0, nsel = 0, p, i; cv_code rc = CV_OK; long long total = 0;
    stem = cv_stem(op->inputs[0]);
    if (!stem) return oom(err);
    if (op->split_mode == PDF_SPLIT_EVERY_PAGE) { nparts = d->npages; total = d->npages; }
    else if (op->split_mode == PDF_SPLIT_EVERY_N) { nparts = (d->npages + op->split_n - 1) / op->split_n; total = d->npages; }
    else {
        nparts = op->n_ranges;
        for (i = 0; i < op->n_ranges; i++) {
            if (op->ranges[i][1] >= d->npages) { free(stem); return index_err(err, "page does not exist in the document", "op.ranges[%d]", i); }
            total += op->ranges[i][1] - op->ranges[i][0] + 1;
        }
    }
    if (total > MAX_TOTAL_SELS) { free(stem); return cv_fail(err, CV_E_LIMIT_EXCEEDED, "too many pages in the result"); }
    sel = (sel_t *)malloc((size_t)(total ? total : 1) * sizeof(sel_t));
    ps = (int *)malloc((size_t)(nparts + 1) * sizeof(int));
    names = (char **)calloc((size_t)nparts, sizeof(char *));
    if (!sel || !ps || !names) { rc = oom(err); goto done; }
    for (p = 0; p < nparts; p++) {
        int a, b;
        if (op->split_mode == PDF_SPLIT_EVERY_PAGE) { a = b = p; }
        else if (op->split_mode == PDF_SPLIT_EVERY_N) { a = p * op->split_n; b = a + op->split_n - 1; if (b >= d->npages) b = d->npages - 1; }
        else { a = op->ranges[p][0]; b = op->ranges[p][1]; }
        ps[p] = nsel;
        for (i = a; i <= b; i++) { sel[nsel].doc = 0; sel[nsel].page = i; sel[nsel].rotate = 0; nsel++; }
        names[p] = op->split_mode == PDF_SPLIT_EVERY_PAGE ? fmt_name("%s - p\xC3\xA1gina %d.pdf", stem, p + 1) : fmt_name("%s - parte %d.pdf", stem, p + 1);
        if (!names[p]) { rc = oom(err); goto done; }
    }
    ps[nparts] = nsel;
    folder = join_name(stem, " (dividido)");
    if (!folder) { rc = oom(err); goto done; }
    rc = run_parts(r, folder, sel, ps, nparts, names, outputs, skipped, err);
done:
    free(sel); free(ps); free_names(names, nparts); free(stem); free(folder);
    return rc;
}

static cv_code run_extract_separate(run_t *r, cv_pdf_outputs *outputs, int *skipped, cv_error *err) {
    const cv_pdf_op *op = r->op; pdf_doc *d = &r->docs[0]; sel_t *sel = NULL; int *ps = NULL; char **names = NULL, *stem = NULL, *folder = NULL;
    int p, q2, nparts = op->n_pages; cv_code rc;
    if ((rc = check_pages_in_range(op->pages, op->n_pages, d->npages, "op.pages[%d]", err)) != CV_OK) return rc;
    stem = cv_stem(op->inputs[0]);
    if (!stem) return oom(err);
    sel = (sel_t *)malloc((size_t)nparts * sizeof(sel_t));
    ps = (int *)malloc((size_t)(nparts + 1) * sizeof(int));
    names = (char **)calloc((size_t)nparts, sizeof(char *));
    if (!sel || !ps || !names) { rc = oom(err); goto done; }
    for (p = 0; p < nparts; p++) {
        int dup = 0;
        sel[p].doc = 0; sel[p].page = op->pages[p]; sel[p].rotate = 0; ps[p] = p;
        for (q2 = 0; q2 < p; q2++) if (op->pages[q2] == op->pages[p]) dup++;
        if (!dup) names[p] = fmt_name("%s - p\xC3\xA1gina %d.pdf", stem, op->pages[p] + 1);
        else {
            char *base = fmt_name("%s - p\xC3\xA1gina %d", stem, op->pages[p] + 1);
            names[p] = base ? (char *)malloc(strlen(base) + 24) : NULL;
            if (names[p]) _snprintf(names[p], strlen(base) + 23, "%s (%d).pdf", base, dup + 1);
            free(base);
        }
        if (!names[p]) { rc = oom(err); goto done; }
    }
    ps[nparts] = nparts;
    folder = join_name(stem, " (p\xC3\xA1ginas extra\xC3\xAD" "das)");
    if (!folder) { rc = oom(err); goto done; }
    rc = run_parts(r, folder, sel, ps, nparts, names, outputs, skipped, err);
done:
    free(sel); free(ps); free_names(names, nparts); free(stem); free(folder);
    return rc;
}

/* -------------------------------------------------------------- entry point */
cv_code cv_pdf_run(const cv_pdf_op *op, const cv_outspec *out, const cv_pdf_services *svc, cv_ctx *ctx, cv_pdf_outputs *outputs,
                   int *skipped, cv_error *err) {
    run_t r; cv_ctx local; cv_code rc;
    memset(outputs, 0, sizeof *outputs);
    *skipped = 0;
    if (!op || !out) return cv_fail(err, CV_E_INVALID_REQUEST, "missing operation");
    if (!ctx) { memset(&local, 0, sizeof local); ctx = &local; }
    memset(&r, 0, sizeof r);
    r.op = op; r.out = out; r.svc = svc; r.ctx = ctx;
    if (out->mode == 1 && out->folder[0]) r.dir = cv_norm_path(out->folder);
    else r.dir = cv_dirname(op->inputs[0]);
    if (!r.dir) return oom(err);
    cv_progress(ctx, 0.0, "read");
    if ((rc = open_all(&r, err)) != CV_OK) goto done;
    switch (op->tool) {
    case PDF_T_MERGE:       rc = run_single(&r, produce_merge, " (unido)", outputs, skipped, err); break;
    case PDF_T_ORGANIZE:    rc = run_single(&r, produce_organize, " (organizado)", outputs, skipped, err); break;
    case PDF_T_SPLIT:       rc = run_split(&r, outputs, skipped, err); break;
    case PDF_T_EXTRACT:     rc = op->separate ? run_extract_separate(&r, outputs, skipped, err)
                                              : run_single(&r, produce_extract, " (extra\xC3\xAD" "do)", outputs, skipped, err); break;
    case PDF_T_REMOVE:      rc = run_single(&r, produce_remove, " (p\xC3\xA1ginas removidas)", outputs, skipped, err); break;
    case PDF_T_ROTATE:      rc = run_single(&r, produce_rotate, " (girado)", outputs, skipped, err); break;
    case PDF_T_PAGENUMBERS: rc = run_single(&r, produce_pagenumbers, " (numerado)", outputs, skipped, err); break;
    case PDF_T_CROP:        rc = run_single(&r, produce_crop, " (recortado)", outputs, skipped, err); break;
    case PDF_T_EDIT:        rc = run_single(&r, produce_edit, " (editado)", outputs, skipped, err); break;
    case PDF_T_OCR:         rc = run_single(&r, produce_ocr, " (OCR)", outputs, skipped, err); break;
    default: rc = cv_fail(err, CV_E_INVALID_REQUEST, "unknown tool");
    }
done:
    close_all(&r);
    free(r.dir);
    if (rc != CV_OK) {
        cv_pdf_outputs_free(outputs);
        if (err && !err->path[0] && op->n_inputs > 0) strncpy(err->path, op->inputs[0], sizeof err->path - 1);
    } else if (!*skipped) cv_progress(ctx, 1.0, "write");
    return rc;
}
