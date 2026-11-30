/* PDF tools - overlay content (edit items, page numbers, OCR text layer), docs/pdf-tools.md section 8.
 * The overlay is appended after the original content, which is wrapped in q ... Q. */
#include "pdf_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define KAPPA 0.5523
#define MAX_IMAGES 100

static const char *const k_font_names[12] = {
    "Helvetica", "Helvetica-Bold", "Helvetica-Oblique", "Helvetica-BoldOblique",
    "Times-Roman", "Times-Bold", "Times-Italic", "Times-BoldItalic",
    "Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique"};

void pdf_edit_doc_init(pdf_edit_doc *e, qpdf_data q, cv_warnings *w, cv_ctx *ctx) {
    memset(e, 0, sizeof *e);
    e->q = q; e->warn = w; e->ctx = ctx;
}

void pdf_edit_doc_free(pdf_edit_doc *e) {
    int i;
    for (i = 0; i < e->n_imgs; i++) free(e->imgs[i].path);
    free(e->imgs); free(e->gs);
    memset(e, 0, sizeof *e);
}

static cv_code oom(cv_error *err) { return cv_fail(err, CV_E_INTERNAL, "out of memory"); }

static cv_code qfail(qpdf_data q, cv_error *err, const char *what) {
    if (qpdf_has_error(q)) return pdf_qpdf_fail(q, err, CV_E_ENCODE_FAILED, what);
    return CV_OK;
}

/* ------------------------------------------------------- shared objects */
static qpdf_oh doc_font(pdf_edit_doc *d, int idx) {
    if (!d->font_obj[idx]) {
        char s[200]; qpdf_oh o;
        _snprintf(s, sizeof s - 1, "<< /Type /Font /Subtype /Type1 /BaseFont /%s /Encoding /WinAnsiEncoding >>", k_font_names[idx]);
        s[sizeof s - 1] = 0;
        o = qpdf_oh_parse(d->q, s);
        d->font_obj[idx] = qpdf_make_indirect_object(d->q, o);
    }
    return d->font_obj[idx];
}

static qpdf_oh doc_gs(pdf_edit_doc *d, int key) {
    int i; void *p; pdf_buf b; char s[96]; qpdf_oh o, r;
    for (i = 0; i < d->n_gs; i++) if (d->gs[i].key == key) return d->gs[i].obj;
    pdf_buf_init(&b);
    pdf_buf_puts(&b, "<< /Type /ExtGState /CA "); pdf_buf_num(&b, key / 1000.0);
    pdf_buf_puts(&b, " /ca "); pdf_buf_num(&b, key / 1000.0); pdf_buf_puts(&b, " >>");
    if (b.oom) { pdf_buf_free(&b); return 0; }
    _snprintf(s, sizeof s - 1, "%s", b.p); s[sizeof s - 1] = 0;
    pdf_buf_free(&b);
    o = qpdf_oh_parse(d->q, s);
    r = qpdf_make_indirect_object(d->q, o);
    p = realloc(d->gs, (size_t)(d->n_gs + 1) * sizeof d->gs[0]);
    if (!p) return 0;
    d->gs = (pdf_gs_ent *)p;
    d->gs[d->n_gs].key = key; d->gs[d->n_gs].obj = r; d->n_gs++;
    d->used_transparency = 1;
    return r;
}

static qpdf_oh doc_stream_const(pdf_edit_doc *d, qpdf_oh *slot, const char *data) {
    if (!*slot) {
        qpdf_oh s = qpdf_oh_new_stream(d->q), f = qpdf_oh_new_null(d->q), p = qpdf_oh_new_null(d->q);
        qpdf_oh_replace_stream_data(d->q, s, (const unsigned char *)data, strlen(data), f, p);
        *slot = s;
    }
    return *slot;
}

/* Streaming Flate of the RGB (mode 0) or alpha (mode 1) plane of a bitmap. */
static int deflate_plane(const cv_bitmap *bm, int mode, uint8_t **out, size_t *outn, cv_ctx *ctx) {
    z_stream zs; pdf_buf ob; uint8_t chunk[65536]; uint8_t *row; size_t rowlen = (size_t)bm->w * (mode ? 1u : 3u);
    uint32_t y, x; int ok = 1;
    *out = NULL; *outn = 0;
    row = (uint8_t *)malloc(rowlen ? rowlen : 1);
    if (!row) return 0;
    memset(&zs, 0, sizeof zs);
    if (deflateInit(&zs, 6) != Z_OK) { free(row); return 0; }
    pdf_buf_init(&ob);
    for (y = 0; y < bm->h && ok; y++) {
        const uint8_t *s = bm->bgra + (size_t)y * bm->w * 4;
        int fl;
        if (cv_cancelled(ctx)) { ok = 0; break; }
        if (mode) for (x = 0; x < bm->w; x++) row[x] = s[x * 4 + 3];
        else for (x = 0; x < bm->w; x++) { row[x * 3] = s[x * 4 + 2]; row[x * 3 + 1] = s[x * 4 + 1]; row[x * 3 + 2] = s[x * 4]; }
        zs.next_in = row; zs.avail_in = (uInt)rowlen;
        fl = (y + 1 == bm->h) ? Z_FINISH : Z_NO_FLUSH;
        do {
            int r;
            zs.next_out = chunk; zs.avail_out = sizeof chunk;
            r = deflate(&zs, fl);
            if (r == Z_STREAM_ERROR) { ok = 0; break; }
            if (!pdf_buf_put(&ob, chunk, sizeof chunk - zs.avail_out)) { ok = 0; break; }
            if (r == Z_STREAM_END) break;
        } while (zs.avail_out == 0 || zs.avail_in > 0 || fl == Z_FINISH);
    }
    deflateEnd(&zs);
    free(row);
    if (!ok) { pdf_buf_free(&ob); return 0; }
    *out = (uint8_t *)ob.p; *outn = ob.len;
    return 1;
}

static qpdf_oh make_flate_stream(qpdf_data q, const uint8_t *data, size_t n) {
    qpdf_oh s = qpdf_oh_new_stream(q), f = qpdf_oh_new_name(q, "/FlateDecode"), p = qpdf_oh_new_null(q);
    qpdf_oh_replace_stream_data(q, s, data, n, f, p);
    return s;
}

static cv_code doc_image(pdf_edit_doc *d, const char *path, qpdf_oh *obj, cv_error *err) {
    int i; cv_options o; cv_bitmap bm; cv_code rc; uint8_t *rgb = NULL, *al = NULL; size_t rgbn = 0, aln = 0; qpdf_oh s, dict;
    char *np = cv_norm_path(path);
    for (i = 0; i < d->n_imgs; i++) if (np && cv_path_equal(d->imgs[i].path, np)) { *obj = d->imgs[i].obj; free(np); return CV_OK; }
    if (!np) return oom(err);
    if (d->n_imgs >= MAX_IMAGES) { free(np); return cv_fail(err, CV_E_LIMIT_EXCEEDED, "more than %d distinct images", MAX_IMAGES); }
    cv_options_defaults(&o);
    cv_wic_init_thread();
    rc = cv_image_load(path, &o.image, 0, &bm, d->ctx, err);
    if (rc != CV_OK) { if (!err->path[0]) strncpy(err->path, path, sizeof err->path - 1); free(np); return rc; }
    if (!deflate_plane(&bm, 0, &rgb, &rgbn, d->ctx) || (bm.has_alpha && !deflate_plane(&bm, 1, &al, &aln, d->ctx))) {
        free(rgb); free(al); cv_bitmap_free(&bm); free(np);
        return cv_cancelled(d->ctx) ? cv_fail(err, CV_E_CANCELLED, "cancelled") : cv_fail(err, CV_E_ENCODE_FAILED, "cannot compress the image");
    }
    s = make_flate_stream(d->q, rgb, rgbn);
    dict = qpdf_oh_get_dict(d->q, s);
    qpdf_oh_replace_key(d->q, dict, "/Type", qpdf_oh_new_name(d->q, "/XObject"));
    qpdf_oh_replace_key(d->q, dict, "/Subtype", qpdf_oh_new_name(d->q, "/Image"));
    qpdf_oh_replace_key(d->q, dict, "/Width", qpdf_oh_new_integer(d->q, (long long)bm.w));
    qpdf_oh_replace_key(d->q, dict, "/Height", qpdf_oh_new_integer(d->q, (long long)bm.h));
    qpdf_oh_replace_key(d->q, dict, "/ColorSpace", qpdf_oh_new_name(d->q, "/DeviceRGB"));
    qpdf_oh_replace_key(d->q, dict, "/BitsPerComponent", qpdf_oh_new_integer(d->q, 8));
    if (al) {
        qpdf_oh ms = make_flate_stream(d->q, al, aln), md = qpdf_oh_get_dict(d->q, ms);
        qpdf_oh_replace_key(d->q, md, "/Type", qpdf_oh_new_name(d->q, "/XObject"));
        qpdf_oh_replace_key(d->q, md, "/Subtype", qpdf_oh_new_name(d->q, "/Image"));
        qpdf_oh_replace_key(d->q, md, "/Width", qpdf_oh_new_integer(d->q, (long long)bm.w));
        qpdf_oh_replace_key(d->q, md, "/Height", qpdf_oh_new_integer(d->q, (long long)bm.h));
        qpdf_oh_replace_key(d->q, md, "/ColorSpace", qpdf_oh_new_name(d->q, "/DeviceGray"));
        qpdf_oh_replace_key(d->q, md, "/BitsPerComponent", qpdf_oh_new_integer(d->q, 8));
        qpdf_oh_replace_key(d->q, dict, "/SMask", ms);
        d->used_transparency = 1;
    }
    free(rgb); free(al); cv_bitmap_free(&bm);
    if ((rc = qfail(d->q, err, "cannot build the image object")) != CV_OK) { free(np); return rc; }
    {
        void *p = realloc(d->imgs, (size_t)(d->n_imgs + 1) * sizeof d->imgs[0]);
        if (!p) { free(np); return oom(err); }
        d->imgs = (pdf_img_ent *)p;
        d->imgs[d->n_imgs].path = np; d->imgs[d->n_imgs].obj = s; d->n_imgs++;
    }
    *obj = s;
    return CV_OK;
}

/* ----------------------------------------------------------- page level */
cv_code pdf_page_begin(pdf_page_edit *pe, pdf_edit_doc *d, qpdf_oh page, cv_error *err) {
    double m[6]; int ht;
    memset(pe, 0, sizeof *pe);
    pe->doc = d; pe->page = page;
    pdf_page_geom(d->q, page, &pe->vb, &ht);
    pdf_vbox_display_size(&pe->vb, &pe->disp_w, &pe->disp_h);
    pdf_buf_init(&pe->buf);
    pdf_display_matrix(&pe->vb, m);
    pdf_buf_puts(&pe->buf, "q\n");
    pdf_buf_nums_op(&pe->buf, m, 6, "cm");
    return pe->buf.oom ? oom(err) : CV_OK;
}

void pdf_page_abort(pdf_page_edit *pe) {
    pdf_buf_free(&pe->buf);
    free(pe->gs); free(pe->ims);
    memset(pe, 0, sizeof *pe);
}

static void copy_dict_keys(qpdf_data q, qpdf_oh from, qpdf_oh to) {
    char **keys; int n = pdf_dict_keys(q, from, &keys, 1 << 20), i;
    for (i = 0; i < n; i++) {
        qpdf_oh v = qpdf_oh_get_key(q, from, keys[i]);
        qpdf_oh_replace_key(q, to, keys[i], v);
    }
    pdf_keys_free(keys, n);
}

static cv_code ensure_res(pdf_page_edit *pe, cv_error *err) {
    qpdf_data q = pe->doc->q; qpdf_oh r, nr;
    if (pe->res) return CV_OK;
    r = qpdf_oh_get_key(q, pe->page, "/Resources");
    nr = qpdf_oh_new_dictionary(q);
    if (qpdf_oh_is_dictionary(q, r)) copy_dict_keys(q, r, nr);
    qpdf_oh_replace_key(q, pe->page, "/Resources", nr);
    pe->res = nr;
    return qfail(q, err, "cannot prepare page resources");
}

static cv_code ensure_cat(pdf_page_edit *pe, qpdf_oh *slot, const char *key, cv_error *err) {
    qpdf_data q = pe->doc->q; qpdf_oh c, nc; cv_code rc;
    if (*slot) return CV_OK;
    if ((rc = ensure_res(pe, err)) != CV_OK) return rc;
    c = qpdf_oh_get_key(q, pe->res, key);
    nc = qpdf_oh_new_dictionary(q);
    if (qpdf_oh_is_dictionary(q, c)) copy_dict_keys(q, c, nc);
    qpdf_oh_replace_key(q, pe->res, key, nc);
    *slot = nc;
    return qfail(q, err, "cannot prepare page resources");
}

/* Adds `obj` to the category dictionary under a fresh name /<prefix><n>; returns n (>0) or 0. */
static int add_named(pdf_page_edit *pe, qpdf_oh cat, const char *prefix, int *counter, qpdf_oh obj) {
    char nm[48]; int guard = 0;
    do {
        _snprintf(nm, sizeof nm - 1, "/%s%d", prefix, ++*counter); nm[sizeof nm - 1] = 0;
    } while (qpdf_oh_has_key(pe->doc->q, cat, nm) && ++guard < 1000000);
    qpdf_oh_replace_key(pe->doc->q, cat, nm, obj);
    return *counter;
}

static cv_code page_font(pdf_page_edit *pe, int idx, int *name, cv_error *err) {
    cv_code rc;
    if (pe->font_name[idx]) { *name = pe->font_name[idx]; return CV_OK; }
    if ((rc = ensure_cat(pe, &pe->fonts, "/Font", err)) != CV_OK) return rc;
    pe->font_name[idx] = add_named(pe, pe->fonts, "CvF", &pe->next_font, doc_font(pe->doc, idx));
    *name = pe->font_name[idx];
    return CV_OK;
}

static cv_code page_gs(pdf_page_edit *pe, double opacity, int *name, cv_error *err) {
    int key = (int)floor(opacity * 1000.0 + 0.5), i; cv_code rc; qpdf_oh o; void *p;
    for (i = 0; i < pe->n_gs; i++) if (pe->gs[i].key == key) { *name = pe->gs[i].name; return CV_OK; }
    if ((rc = ensure_cat(pe, &pe->gss, "/ExtGState", err)) != CV_OK) return rc;
    o = doc_gs(pe->doc, key);
    if (!o) return oom(err);
    p = realloc(pe->gs, (size_t)(pe->n_gs + 1) * sizeof pe->gs[0]);
    if (!p) return oom(err);
    pe->gs = (pdf_pgs_ent *)p;
    pe->gs[pe->n_gs].key = key;
    pe->gs[pe->n_gs].name = add_named(pe, pe->gss, "CvGs", &pe->next_gs, o);
    *name = pe->gs[pe->n_gs].name; pe->n_gs++;
    return CV_OK;
}

static cv_code page_image(pdf_page_edit *pe, const char *path, int *name, cv_error *err) {
    qpdf_oh obj; cv_code rc; int i; void *p;
    if ((rc = doc_image(pe->doc, path, &obj, err)) != CV_OK) return rc;
    for (i = 0; i < pe->n_ims; i++) if (pe->ims[i].obj == obj) { *name = pe->ims[i].name; return CV_OK; }
    if ((rc = ensure_cat(pe, &pe->xobjs, "/XObject", err)) != CV_OK) return rc;
    p = realloc(pe->ims, (size_t)(pe->n_ims + 1) * sizeof pe->ims[0]);
    if (!p) return oom(err);
    pe->ims = (pdf_pim_ent *)p;
    pe->ims[pe->n_ims].obj = obj;
    pe->ims[pe->n_ims].name = add_named(pe, pe->xobjs, "CvIm", &pe->next_im, obj);
    *name = pe->ims[pe->n_ims].name; pe->n_ims++;
    return CV_OK;
}

/* ------------------------------------------------------------- emitters */
static void put_color(pdf_buf *b, long c, int stroke) {
    double v[3]; v[0] = ((c >> 16) & 0xFF) / 255.0; v[1] = ((c >> 8) & 0xFF) / 255.0; v[2] = (c & 0xFF) / 255.0;
    pdf_buf_nums_op(b, v, 3, stroke ? "RG" : "rg");
}

static cv_code put_gs(pdf_page_edit *pe, double opacity, cv_error *err) {
    int nm; cv_code rc; char t[40];
    if (opacity >= 0.9995) return CV_OK;
    if ((rc = page_gs(pe, opacity, &nm, err)) != CV_OK) return rc;
    _snprintf(t, sizeof t - 1, "/CvGs%d gs\n", nm); t[sizeof t - 1] = 0;
    pdf_buf_puts(&pe->buf, t);
    return CV_OK;
}

cv_code pdf_page_add_text(pdf_page_edit *pe, int family, int bold, int italic, double size, long color, double opacity,
                          double x, double baseline, const uint8_t *s, size_t n, cv_error *err) {
    int fi = family * 4 + (bold ? 1 : 0) + (italic ? 2 : 0), nm; cv_code rc; pdf_buf *b = &pe->buf; char t[48]; double tm[6];
    if (!n) return CV_OK;
    if ((rc = page_font(pe, fi, &nm, err)) != CV_OK) return rc;
    pdf_buf_puts(b, "q\n");
    if ((rc = put_gs(pe, opacity, err)) != CV_OK) return rc;
    put_color(b, color, 0);
    _snprintf(t, sizeof t - 1, "BT\n/CvF%d ", nm); t[sizeof t - 1] = 0;
    pdf_buf_puts(b, t); pdf_buf_num(b, size); pdf_buf_puts(b, " Tf\n");
    tm[0] = 1; tm[1] = 0; tm[2] = 0; tm[3] = -1; tm[4] = x; tm[5] = baseline;
    pdf_buf_nums_op(b, tm, 6, "Tm");
    pdf_buf_pdfstr(b, s, n); pdf_buf_puts(b, " Tj\nET\nQ\n");
    return b->oom ? oom(err) : CV_OK;
}

static void path_poly(pdf_buf *b, const pdf_pt *p, int n, int closed) {
    int i; double v[2];
    for (i = 0; i < n; i++) { v[0] = p[i].x; v[1] = p[i].y; pdf_buf_nums_op(b, v, 2, i ? "l" : "m"); }
    if (closed) pdf_buf_puts(b, "h\n");
}

static void path_ellipse(pdf_buf *b, double x, double y, double w, double h) {
    double cx = x + w / 2, cy = y + h / 2, rx = w / 2, ry = h / 2, v[6];
    v[0] = cx + rx; v[1] = cy; pdf_buf_nums_op(b, v, 2, "m");
    v[0] = cx + rx; v[1] = cy + KAPPA * ry; v[2] = cx + KAPPA * rx; v[3] = cy + ry; v[4] = cx; v[5] = cy + ry; pdf_buf_nums_op(b, v, 6, "c");
    v[0] = cx - KAPPA * rx; v[1] = cy + ry; v[2] = cx - rx; v[3] = cy + KAPPA * ry; v[4] = cx - rx; v[5] = cy; pdf_buf_nums_op(b, v, 6, "c");
    v[0] = cx - rx; v[1] = cy - KAPPA * ry; v[2] = cx - KAPPA * rx; v[3] = cy - ry; v[4] = cx; v[5] = cy - ry; pdf_buf_nums_op(b, v, 6, "c");
    v[0] = cx + KAPPA * rx; v[1] = cy - ry; v[2] = cx + rx; v[3] = cy - KAPPA * ry; v[4] = cx + rx; v[5] = cy; pdf_buf_nums_op(b, v, 6, "c");
    pdf_buf_puts(b, "h\n");
}

static const char *paint_op(long stroke, long fill, int allow_fill) {
    int s = stroke >= 0, f = allow_fill && fill >= 0;
    return s && f ? "B\n" : f ? "f\n" : s ? "S\n" : "n\n";
}

cv_code pdf_page_add_item(pdf_page_edit *pe, const pdf_item *it, cv_error *err) {
    pdf_buf *b = &pe->buf; cv_code rc; int i; double v[6];
    switch (it->type) {
    case PI_TEXT: {
        for (i = 0; i < it->nlines; i++) {
            size_t n; int rep = 0; uint8_t *cp = pdf_utf8_to_cp1252(it->lines[i].text, strlen(it->lines[i].text), &n, &rep);
            if (!cp) return oom(err);
            if (rep) cv_warn(pe->doc->warn, "pdf_text_replaced");
            rc = pdf_page_add_text(pe, it->font, it->bold, it->italic, it->size, it->color, it->opacity, it->x + it->lines[i].dx,
                                   pdf_text_baseline(it->font, it->y, it->size, i), cp, n, err);
            free(cp);
            if (rc != CV_OK) return rc;
        }
        break;
    }
    case PI_IMAGE: {
        int nm; char t[40];
        if ((rc = page_image(pe, it->path, &nm, err)) != CV_OK) return rc;
        pdf_buf_puts(b, "q\n");
        if ((rc = put_gs(pe, it->opacity, err)) != CV_OK) return rc;
        v[0] = it->w; v[1] = 0; v[2] = 0; v[3] = -it->h; v[4] = it->x; v[5] = it->y + it->h;
        pdf_buf_nums_op(b, v, 6, "cm");
        _snprintf(t, sizeof t - 1, "/CvIm%d Do\nQ\n", nm); t[sizeof t - 1] = 0;
        pdf_buf_puts(b, t);
        break;
    }
    case PI_INK:
        pdf_buf_puts(b, "q\n");
        if ((rc = put_gs(pe, it->opacity, err)) != CV_OK) return rc;
        put_color(b, it->color, 1);
        pdf_buf_num(b, it->stroke_w); pdf_buf_puts(b, " w\n1 J\n1 j\n");
        if (it->npts == 1) {
            v[0] = it->pts[0].x; v[1] = it->pts[0].y;
            pdf_buf_nums_op(b, v, 2, "m"); pdf_buf_nums_op(b, v, 2, "l");
        } else path_poly(b, it->pts, it->npts, 0);
        pdf_buf_puts(b, "S\nQ\n");
        break;
    case PI_RECT: case PI_ELLIPSE: case PI_POLYGON: case PI_LINE: case PI_ARROW: {
        int is_line = it->type == PI_LINE || it->type == PI_ARROW;
        int allow_fill = !(is_line || (it->type == PI_POLYGON && !it->closed));
        pdf_buf_puts(b, "q\n");
        if ((rc = put_gs(pe, it->opacity, err)) != CV_OK) return rc;
        if (it->stroke_color >= 0) put_color(b, it->stroke_color, 1);
        if (allow_fill && it->fill_color >= 0) put_color(b, it->fill_color, 0);
        pdf_buf_num(b, it->stroke_w); pdf_buf_puts(b, " w\n");
        if (it->type == PI_RECT || it->type == PI_ELLIPSE) {
            if (it->rotation != 0.0) {
                double th = it->rotation * 3.14159265358979323846 / 180.0, c = cos(th), s = sin(th);
                double cx = it->x + it->w / 2, cy = it->y + it->h / 2;
                v[0] = c; v[1] = s; v[2] = -s; v[3] = c; v[4] = cx - c * cx + s * cy; v[5] = cy - s * cx - c * cy;
                pdf_buf_nums_op(b, v, 6, "cm");
            }
            if (it->type == PI_RECT) { v[0] = it->x; v[1] = it->y; v[2] = it->w; v[3] = it->h; pdf_buf_nums_op(b, v, 4, "re"); }
            else path_ellipse(b, it->x, it->y, it->w, it->h);
            pdf_buf_puts(b, paint_op(it->stroke_color, it->fill_color, 1));
        } else if (it->type == PI_POLYGON) {
            path_poly(b, it->pts, it->npts, it->closed);
            pdf_buf_puts(b, paint_op(it->stroke_color, it->fill_color, allow_fill));
        } else if (it->type == PI_LINE) {
            v[0] = it->from.x; v[1] = it->from.y; pdf_buf_nums_op(b, v, 2, "m");
            v[0] = it->to.x; v[1] = it->to.y; pdf_buf_nums_op(b, v, 2, "l");
            pdf_buf_puts(b, "S\n");
        } else {
            pdf_arrow a;
            if (pdf_arrow_geometry(it->from.x, it->from.y, it->to.x, it->to.y, it->stroke_w, &a)) {
                if (a.has_shaft) {
                    pdf_buf_nums_op(b, a.shaft, 2, "m"); pdf_buf_nums_op(b, a.shaft + 2, 2, "l");
                    pdf_buf_puts(b, "S\n");
                }
                put_color(b, it->stroke_color, 0);
                pdf_buf_nums_op(b, a.head, 2, "m"); pdf_buf_nums_op(b, a.head + 2, 2, "l"); pdf_buf_nums_op(b, a.head + 4, 2, "l");
                pdf_buf_puts(b, "h\nf\n");
            }
        }
        pdf_buf_puts(b, "Q\n");
        break;
    }
    default: break;
    }
    return b->oom ? oom(err) : CV_OK;
}

cv_code pdf_page_add_ocr_line(pdf_page_edit *pe, const pdf_ocr_box *words, int n, cv_error *err) {
    pdf_buf *b = &pe->buf; int nm, i, emitted = 0; cv_code rc; char t[48];
    if (n <= 0) return CV_OK;
    if ((rc = page_font(pe, 0, &nm, err)) != CV_OK) return rc;
    for (i = 0; i < n; i++) {
        size_t cn; int rep = 0; uint8_t *cp; double size, wd, tz, tm[6];
        if (!words[i].text || !words[i].text[0]) continue;
        if (!(words[i].h > 0) || !(words[i].w > 0)) continue;
        cp = pdf_utf8_to_cp1252(words[i].text, strlen(words[i].text), &cn, &rep);
        if (!cp) return oom(err);
        if (rep) cv_warn(pe->doc->warn, "pdf_text_replaced");
        if (cn == 0) { free(cp); continue; }
        size = words[i].h; if (size < 1) size = 1; if (size > 400) size = 400;
        wd = pdf_helv_text_width(cp, cn, size);
        tz = wd > 0 ? 100.0 * words[i].w / wd : 100.0;
        if (tz < 1) tz = 1; if (tz > 1000) tz = 1000;
        if (!emitted) {
            _snprintf(t, sizeof t - 1, "q\nBT\n3 Tr\n"); pdf_buf_puts(b, t);
            emitted = 1;
        }
        _snprintf(t, sizeof t - 1, "/CvF%d ", nm); t[sizeof t - 1] = 0;
        pdf_buf_puts(b, t); pdf_buf_num(b, size); pdf_buf_puts(b, " Tf\n");
        pdf_buf_num(b, tz); pdf_buf_puts(b, " Tz\n");
        tm[0] = 1; tm[1] = 0; tm[2] = 0; tm[3] = -1; tm[4] = words[i].x; tm[5] = words[i].y + words[i].h * 0.81;
        pdf_buf_nums_op(b, tm, 6, "Tm");
        {
            /* a space after every word except the last one of the line */
            uint8_t *with = (uint8_t *)malloc(cn + 1);
            if (!with) { free(cp); return oom(err); }
            memcpy(with, cp, cn);
            if (i + 1 < n) with[cn++] = ' ';
            pdf_buf_pdfstr(b, with, cn); pdf_buf_puts(b, " Tj\n");
            free(with);
        }
        free(cp);
    }
    if (emitted) pdf_buf_puts(b, "ET\nQ\n");
    return b->oom ? oom(err) : CV_OK;
}

cv_code pdf_page_finish(pdf_page_edit *pe, cv_error *err) {
    pdf_edit_doc *d = pe->doc; qpdf_data q = d->q; cv_code rc = CV_OK;
    uint8_t *z = NULL; size_t zn = 0; qpdf_oh orig, arr, ov;
    pdf_buf_puts(&pe->buf, "Q\n");
    if (pe->buf.oom) { rc = oom(err); goto done; }
    if (!pdf_deflate(pe->buf.p, pe->buf.len, &z, &zn)) { rc = cv_fail(err, CV_E_ENCODE_FAILED, "cannot compress the overlay"); goto done; }
    ov = make_flate_stream(q, z, zn);
    arr = qpdf_oh_new_array(q);
    qpdf_oh_append_item(q, arr, doc_stream_const(d, &d->q_stream, "q\n"));
    orig = qpdf_oh_get_key(q, pe->page, "/Contents");
    if (qpdf_oh_is_stream(q, orig)) qpdf_oh_append_item(q, arr, orig);
    else if (qpdf_oh_is_array(q, orig)) {
        int i, n = qpdf_oh_get_array_n_items(q, orig);
        for (i = 0; i < n; i++) {
            qpdf_oh it = qpdf_oh_get_array_item(q, orig, i);
            if (qpdf_oh_is_stream(q, it)) qpdf_oh_append_item(q, arr, it);
        }
    }
    qpdf_oh_append_item(q, arr, doc_stream_const(d, &d->cap_q_stream, "Q\n"));
    qpdf_oh_append_item(q, arr, ov);
    qpdf_oh_replace_key(q, pe->page, "/Contents", arr);
    rc = qfail(q, err, "cannot write the page overlay");
done:
    free(z);
    pdf_page_abort(pe);
    return rc;
}
