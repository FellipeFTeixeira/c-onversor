/* PDF tools - opening documents with qpdf, page geometry and PdfInfo. */
#include "pdf_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void cv_ocr_result_free(cv_ocr_result *r) {
    size_t i;
    if (!r) return;
    for (i = 0; i < r->n; i++) free(r->words[i].text);
    free(r->words);
    r->words = NULL; r->n = 0;
}

void cv_pdf_outputs_free(cv_pdf_outputs *o) {
    int i;
    if (!o) return;
    for (i = 0; i < o->n_files; i++) free(o->files[i]);
    free(o->files); free(o->primary);
    o->files = NULL; o->primary = NULL; o->n_files = 0;
}

/* ------------------------------------------------------------ qpdf helpers */
cv_code pdf_qpdf_fail(qpdf_data q, cv_error *err, cv_code fallback, const char *what) {
    cv_code code = fallback; const char *text = "";
    if (qpdf_has_error(q)) {
        qpdf_error e = qpdf_get_error(q);
        if (e) {
            enum qpdf_error_code_e ec = qpdf_get_error_code(q, e);
            const char *t = qpdf_get_error_full_text(q, e);
            if (t) text = t;
            if (ec == qpdf_e_password) code = CV_E_PDF_PASSWORD_REQUIRED;
        }
    }
    cv_fail(err, code, "%s: %.190s", what, text);
    return code;
}

int pdf_drain_warnings(qpdf_data q) {
    int damaged = 0, n = 0;
    while (n++ < 2000 && qpdf_more_warnings(q)) {
        qpdf_error e = qpdf_next_warning(q);
        if (e && qpdf_get_error_code(q, e) == qpdf_e_damaged_pdf) damaged = 1;
    }
    return damaged;
}

int pdf_dict_keys(qpdf_data q, qpdf_oh dict, char ***keys, int max) {
    int n = 0, cap = 16; char **k = (char **)malloc((size_t)cap * sizeof(char *));
    *keys = NULL;
    if (!k) return 0;
    qpdf_oh_begin_dict_key_iter(q, dict);
    while (n < max && qpdf_oh_dict_more_keys(q)) {
        const char *s = qpdf_oh_dict_next_key(q); char *d;
        if (!s) break;
        d = _strdup(s);
        if (!d) break;
        if (n == cap) {
            char **nk; cap *= 2;
            nk = (char **)realloc(k, (size_t)cap * sizeof(char *));
            if (!nk) { free(d); break; }
            k = nk;
        }
        k[n++] = d;
    }
    *keys = k;
    return n;
}

void pdf_keys_free(char **keys, int n) {
    int i;
    for (i = 0; i < n; i++) free(keys[i]);
    free(keys);
}

int pdf_get_num(qpdf_data q, qpdf_oh oh, double *v) {
    double d;
    if (!qpdf_oh_is_number(q, oh)) return 0;
    d = qpdf_oh_get_numeric_value(q, oh);
    if (!(d == d) || d > 1e12 || d < -1e12) return 0;
    *v = d;
    return 1;
}

qpdf_oh pdf_new_num(qpdf_data q, double v) {
    if (!(v == v)) v = 0;
    if (v == floor(v) && fabs(v) < 1e9) return qpdf_oh_new_integer(q, (long long)v);
    return qpdf_oh_new_real_from_double(q, v, 4);
}

/* -------------------------------------------------------------- documents */
void pdf_doc_close(pdf_doc *d) {
    if (!d) return;
    if (d->q) qpdf_cleanup(&d->q);
    free(d->path);
    memset(d, 0, sizeof *d);
}

cv_code pdf_doc_open(const char *path, pdf_doc *d, cv_error *err) {
    wchar_t *w; HANDLE h; LARGE_INTEGER sz; uint8_t head[1024]; DWORD got = 0; size_t i; int found = 0;
    qpdf_data q = NULL; QPDF_ERROR_CODE rc; int n; qpdf_oh root; int damaged;
    memset(d, 0, sizeof *d);
    w = cv_wpath(path);
    if (!w) return cv_fail(err, CV_E_INVALID_REQUEST, "invalid path");
    h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        cv_code c = cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), path, "cannot open PDF");
        return c;
    }
    if (!GetFileSizeEx(h, &sz)) sz.QuadPart = 0;
    if (!ReadFile(h, head, sizeof head, &got, NULL)) got = 0;
    CloseHandle(h);
    if ((uint64_t)sz.QuadPart > CV_PDF_MAX_FILE) {
        cv_fail(err, CV_E_TOO_LARGE, "PDF larger than 1 GiB");
        strncpy(err->path, path, sizeof err->path - 1);
        return CV_E_TOO_LARGE;
    }
    for (i = 0; i + 5 <= got; i++) if (!memcmp(head + i, "%PDF-", 5)) { found = 1; break; }
    if (!found) {
        cv_fail(err, CV_E_UNSUPPORTED_FORMAT, "not a PDF file");
        strncpy(err->path, path, sizeof err->path - 1);
        return CV_E_UNSUPPORTED_FORMAT;
    }
    d->path = cv_norm_path(path);
    d->size = (uint64_t)sz.QuadPart;
    if (!d->path) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    q = qpdf_init();
    if (!q) { pdf_doc_close(d); return cv_fail(err, CV_E_INTERNAL, "cannot initialise qpdf"); }
    d->q = q;
    qpdf_silence_errors(q);
    qpdf_set_suppress_warnings(q, QPDF_TRUE);
    qpdf_set_attempt_recovery(q, QPDF_TRUE);
    rc = qpdf_read(q, d->path, "");
    if ((rc & QPDF_ERRORS) || qpdf_has_error(q)) {
        cv_code c = pdf_qpdf_fail(q, err, CV_E_DECODE_FAILED, "cannot read PDF");
        strncpy(err->path, path, sizeof err->path - 1);
        pdf_doc_close(d);
        return c;
    }
    damaged = pdf_drain_warnings(q);
    n = qpdf_get_num_pages(q);
    if (n < 0 || qpdf_has_error(q)) {
        cv_code c = pdf_qpdf_fail(q, err, CV_E_DECODE_FAILED, "cannot read the page tree");
        strncpy(err->path, path, sizeof err->path - 1);
        pdf_doc_close(d);
        return c;
    }
    if (n > CV_PDF_MAX_PAGES) {
        cv_fail(err, CV_E_TOO_LARGE, "PDF has more than %d pages", CV_PDF_MAX_PAGES);
        strncpy(err->path, path, sizeof err->path - 1);
        pdf_doc_close(d);
        return CV_E_TOO_LARGE;
    }
    if (n == 0) {
        cv_fail(err, CV_E_DECODE_FAILED, "PDF has no pages");
        strncpy(err->path, path, sizeof err->path - 1);
        pdf_doc_close(d);
        return CV_E_DECODE_FAILED;
    }
    d->npages = n;
    rc = qpdf_push_inherited_attributes_to_page(q);
    if ((rc & QPDF_ERRORS) || qpdf_has_error(q)) {
        cv_code c = pdf_qpdf_fail(q, err, CV_E_DECODE_FAILED, "cannot resolve inherited page attributes");
        strncpy(err->path, path, sizeof err->path - 1);
        pdf_doc_close(d);
        return c;
    }
    if (pdf_drain_warnings(q)) damaged = 1;
    d->repaired = damaged;
    root = qpdf_get_root(q);
    if (qpdf_oh_is_dictionary(q, root))
        d->has_structure = qpdf_oh_has_key(q, root, "/Outlines") || qpdf_oh_has_key(q, root, "/AcroForm");
    qpdf_oh_release(q, root);
    if (qpdf_has_error(q)) qpdf_get_error(q);
    return CV_OK;
}

/* ---------------------------------------------------------------- geometry */
int pdf_read_box(qpdf_data q, qpdf_oh page, const char *key, double b[4]) {
    qpdf_oh oh = qpdf_oh_get_key(q, page, key); int ok = 0;
    if (qpdf_oh_is_array(q, oh) && qpdf_oh_get_array_n_items(q, oh) == 4) {
        int i; double v[4]; ok = 1;
        for (i = 0; i < 4 && ok; i++) {
            qpdf_oh it = qpdf_oh_get_array_item(q, oh, i);
            if (!pdf_get_num(q, it, &v[i])) ok = 0;
            qpdf_oh_release(q, it);
        }
        if (ok) {
            b[0] = v[0] < v[2] ? v[0] : v[2]; b[2] = v[0] < v[2] ? v[2] : v[0];
            b[1] = v[1] < v[3] ? v[1] : v[3]; b[3] = v[1] < v[3] ? v[3] : v[1];
            if (!(b[2] - b[0] > 0.01) || !(b[3] - b[1] > 0.01)) ok = 0;
        }
    }
    qpdf_oh_release(q, oh);
    return ok;
}

static int dict_nonempty(qpdf_data q, qpdf_oh d) {
    int r;
    if (!qpdf_oh_is_dictionary(q, d)) return 0;
    qpdf_oh_begin_dict_key_iter(q, d);
    r = qpdf_oh_dict_more_keys(q) ? 1 : 0;
    return r;
}

static int res_has_fonts(qpdf_data q, qpdf_oh res) {
    qpdf_oh f; int r;
    if (!qpdf_oh_is_dictionary(q, res)) return 0;
    f = qpdf_oh_get_key(q, res, "/Font");
    r = dict_nonempty(q, f);
    qpdf_oh_release(q, f);
    return r;
}

void pdf_page_geom(qpdf_data q, qpdf_oh page, pdf_vbox *vb, int *has_text) {
    double media[4] = {0, 0, 612, 792}, crop[4], r;
    int rot = 0; qpdf_oh rh, res;
    if (has_text) *has_text = 0;
    if (!pdf_read_box(q, page, "/MediaBox", media)) { media[0] = 0; media[1] = 0; media[2] = 612; media[3] = 792; }
    memcpy(crop, media, sizeof crop);
    if (pdf_read_box(q, page, "/CropBox", crop)) {
        double ix0 = crop[0] > media[0] ? crop[0] : media[0], iy0 = crop[1] > media[1] ? crop[1] : media[1];
        double ix1 = crop[2] < media[2] ? crop[2] : media[2], iy1 = crop[3] < media[3] ? crop[3] : media[3];
        if (ix1 - ix0 > 0.01 && iy1 - iy0 > 0.01) { crop[0] = ix0; crop[1] = iy0; crop[2] = ix1; crop[3] = iy1; }
        else memcpy(crop, media, sizeof crop);
    }
    rh = qpdf_oh_get_key(q, page, "/Rotate");
    if (pdf_get_num(q, rh, &r)) {
        long long v = (long long)floor(r);
        rot = (int)(((v % 360) + 360) % 360);
        rot -= rot % 90;
    }
    qpdf_oh_release(q, rh);
    vb->llx = crop[0]; vb->lly = crop[1]; vb->urx = crop[2]; vb->ury = crop[3]; vb->rot = rot;
    if (has_text) {
        res = qpdf_oh_get_key(q, page, "/Resources");
        if (res_has_fonts(q, res)) *has_text = 1;
        else if (qpdf_oh_is_dictionary(q, res)) {
            qpdf_oh xo = qpdf_oh_get_key(q, res, "/XObject");
            if (qpdf_oh_is_dictionary(q, xo)) {
                char **keys; int nk = pdf_dict_keys(q, xo, &keys, 64), i;
                for (i = 0; i < nk && !*has_text; i++) {
                    qpdf_oh x = qpdf_oh_get_key(q, xo, keys[i]);
                    if (qpdf_oh_is_stream(q, x)) {
                        qpdf_oh sd = qpdf_oh_get_dict(q, x), st = qpdf_oh_get_key(q, sd, "/Subtype");
                        const char *nm = qpdf_oh_is_name(q, st) ? qpdf_oh_get_name(q, st) : NULL;
                        if (nm && !strcmp(nm, "/Form")) {
                            qpdf_oh xr = qpdf_oh_get_key(q, sd, "/Resources");
                            if (res_has_fonts(q, xr)) *has_text = 1;
                            qpdf_oh_release(q, xr);
                        }
                        qpdf_oh_release(q, st); qpdf_oh_release(q, sd);
                    }
                    qpdf_oh_release(q, x);
                }
                pdf_keys_free(keys, nk);
            }
            qpdf_oh_release(q, xo);
        }
        qpdf_oh_release(q, res);
    }
    if (qpdf_has_error(q)) qpdf_get_error(q);
}

/* -------------------------------------------------------------------- info */
cv_code cv_pdf_get_info(const char *path, cv_pdf_info *out, cv_error *err) {
    pdf_doc d; cv_code rc; int i;
    out->page_count = 0; out->pages = NULL;
    rc = pdf_doc_open(path, &d, err);
    if (rc != CV_OK) return rc;
    out->pages = (cv_pdf_page *)calloc((size_t)d.npages, sizeof(cv_pdf_page));
    if (!out->pages) { pdf_doc_close(&d); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
    for (i = 0; i < d.npages; i++) {
        qpdf_oh pg = qpdf_get_page_n(d.q, (size_t)i); pdf_vbox vb; int ht = 0; double w, h;
        pdf_page_geom(d.q, pg, &vb, &ht);
        pdf_vbox_display_size(&vb, &w, &h);
        out->pages[i].width = w; out->pages[i].height = h; out->pages[i].rotation = vb.rot; out->pages[i].has_text = ht;
        qpdf_oh_release(d.q, pg);
    }
    out->page_count = d.npages;
    pdf_doc_close(&d);
    return CV_OK;
}

void cv_pdf_info_free(cv_pdf_info *info) {
    if (info) { free(info->pages); info->pages = NULL; info->page_count = 0; }
}

yyjson_mut_val *cv_pdf_info_json(yyjson_mut_doc *d, const char *path, uint64_t size, const cv_pdf_info *info) {
    yyjson_mut_val *o = yyjson_mut_obj(d), *pa = yyjson_mut_arr(d); int i;
    yyjson_mut_obj_add_strcpy(d, o, "path", path);
    yyjson_mut_obj_add_strcpy(d, o, "name", cv_basename(path));
    yyjson_mut_obj_add_uint(d, o, "size", size);
    yyjson_mut_obj_add_int(d, o, "pageCount", info->page_count);
    for (i = 0; i < info->page_count; i++) {
        yyjson_mut_val *p = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, p, "width", info->pages[i].width);
        yyjson_mut_obj_add_real(d, p, "height", info->pages[i].height);
        yyjson_mut_obj_add_int(d, p, "rotation", info->pages[i].rotation);
        yyjson_mut_obj_add_bool(d, p, "hasText", info->pages[i].has_text != 0);
        yyjson_mut_arr_add_val(pa, p);
    }
    yyjson_mut_obj_add_val(d, o, "pages", pa);
    return o;
}
