/* Hand-written PDF 1.4 writer (streamed to disk, exact xref) and images -> PDF. */
#include "engine.h"
#include <zlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ------------------------------------------------------------------ writer */
typedef struct {
    HANDLE h; uint64_t pos; uint8_t buf[1 << 16]; size_t blen; int failed; DWORD werr;
    uint64_t *offs; size_t noffs;
} pdfw;

static void pw_flush(pdfw *w) {
    size_t done = 0;
    while (done < w->blen && !w->failed) {
        DWORD put = 0;
        if (!WriteFile(w->h, w->buf + done, (DWORD)(w->blen - done), &put, NULL) || !put) { w->failed = 1; w->werr = GetLastError(); }
        done += put;
    }
    w->blen = 0;
}
static void pw_write(pdfw *w, const void *d, size_t n) {
    const uint8_t *p = (const uint8_t *)d;
    w->pos += n;
    while (n) {
        size_t room = sizeof w->buf - w->blen, c = n < room ? n : room;
        memcpy(w->buf + w->blen, p, c); w->blen += c; p += c; n -= c;
        if (w->blen == sizeof w->buf) pw_flush(w);
    }
}
static void pw_printf(pdfw *w, const char *fmt, ...) {
    char t[512]; va_list ap; int n;
    va_start(ap, fmt); n = _vsnprintf(t, sizeof t - 1, fmt, ap); va_end(ap);
    if (n < 0) n = (int)sizeof t - 1;
    pw_write(w, t, (size_t)n);
}
static void pw_obj(pdfw *w, size_t num) { w->offs[num] = w->pos; pw_printf(w, "%u 0 obj\n", (unsigned)num); }

/* ---------------------------------------------------------------- JPEG scan */
/* Bounds-checked SOF scan. Returns 1 when the file is a baseline/progressive 8-bit JPEG. */
static int jpeg_info(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h, int *comps) {
    size_t i = 2;
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    while (i + 4 <= n) {
        uint8_t m; size_t len;
        if (d[i] != 0xFF) { i++; continue; }
        while (i < n && d[i] == 0xFF) i++;
        if (i >= n) return 0;
        m = d[i++];
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7) || m == 0) continue;
        if (m == 0xD9 || m == 0xDA) return 0;
        if (i + 2 > n) return 0;
        len = ((size_t)d[i] << 8) | d[i + 1];
        if (len < 2 || i + len > n) return 0;
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (len < 8) return 0;
            if (d[i + 2] != 8) return 0;
            *h = ((uint32_t)d[i + 3] << 8) | d[i + 4];
            *w = ((uint32_t)d[i + 5] << 8) | d[i + 6];
            *comps = d[i + 7];
            return 1;
        }
        if ((m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC)) return 0; /* unsupported SOF kinds */
        i += len;
    }
    return 0;
}

/* ----------------------------------------------------------------- layout */
typedef struct { double pw, ph, x, y, iw, ih; } layout_t;

static void compute_layout(const cv_pdf_opts *p, uint32_t w, uint32_t h, double dpi, layout_t *L) {
    if (p->page_size == 0) {
        double W = w * 72.0 / dpi, H = h * 72.0 / dpi, m = W > H ? W : H;
        if (m > 14400.0) { W *= 14400.0 / m; H *= 14400.0 / m; }
        if (W < 1) W = 1;
        if (H < 1) H = 1;
        L->pw = W; L->ph = H; L->x = 0; L->y = 0; L->iw = W; L->ih = H;
    } else {
        double PW = p->page_size == 1 ? 595.28 : 612.0, PH = p->page_size == 1 ? 841.89 : 792.0, m = p->margin_mm * 72.0 / 25.4;
        double aw, ah, s, sx, sy;
        int landscape = p->orientation == 2 || (p->orientation == 0 && w > h);
        if (landscape) { double t = PW; PW = PH; PH = t; }
        aw = PW - 2 * m; ah = PH - 2 * m;
        if (aw < 1) aw = 1;
        if (ah < 1) ah = 1;
        sx = aw / w; sy = ah / h; s = sx < sy ? sx : sy;
        L->pw = PW; L->ph = PH; L->iw = w * s; L->ih = h * s;
        L->x = (PW - L->iw) / 2; L->y = (PH - L->ih) / 2;
    }
}

/* -------------------------------------------------------- image object I/O */
static cv_code write_image_obj_raw(pdfw *w, size_t num, uint32_t iw, uint32_t ih, const char *cs, const char *filter, const uint8_t *data, size_t n) {
    pw_obj(w, num);
    pw_printf(w, "<< /Type /XObject /Subtype /Image /Width %u /Height %u /ColorSpace /%s /BitsPerComponent 8 /Filter /%s /Length %u >>\nstream\n",
              iw, ih, cs, filter, (unsigned)n);
    pw_write(w, data, n);
    pw_printf(w, "\nendstream\nendobj\n");
    return CV_OK;
}

static cv_code write_flate_image(pdfw *w, size_t num, const cv_bitmap *b, uint32_t bg, cv_error *err) {
    int gray = 1; size_t npx = (size_t)b->w * b->h, i, row; z_stream z; uint8_t *out = NULL; size_t ocap, olen = 0; int zr;
    unsigned br = (bg >> 16) & 255, bgc = (bg >> 8) & 255, bb = bg & 255; uint8_t *line; size_t lsz;
    for (i = 0; i < npx && gray; i++) {
        const uint8_t *s = b->bgra + i * 4;
        if (s[0] != s[1] || s[1] != s[2]) { gray = 0; break; }
    }
    if (gray && b->has_alpha && !(br == bgc && bgc == bb)) gray = 0;
    lsz = (size_t)b->w * (gray ? 1 : 3);
    line = (uint8_t *)malloc(lsz);
    ocap = 1 << 20; out = (uint8_t *)malloc(ocap);
    if (!line || !out) { free(line); free(out); return cv_fail(err, CV_E_TOO_LARGE, "out of memory"); }
    memset(&z, 0, sizeof z);
    if (deflateInit(&z, 6) != Z_OK) { free(line); free(out); return cv_fail(err, CV_E_INTERNAL, "zlib init failed"); }
    for (row = 0; row < b->h; row++) {
        const uint8_t *s = b->bgra + row * (size_t)b->w * 4; uint32_t x;
        for (x = 0; x < b->w; x++, s += 4) {
            unsigned a = s[3], B = s[0], G = s[1], R = s[2];
            if (a != 255) { B = (B * a + bb * (255 - a) + 127) / 255; G = (G * a + bgc * (255 - a) + 127) / 255; R = (R * a + br * (255 - a) + 127) / 255; }
            if (gray) line[x] = (uint8_t)R; else { line[x * 3] = (uint8_t)R; line[x * 3 + 1] = (uint8_t)G; line[x * 3 + 2] = (uint8_t)B; }
        }
        z.next_in = line; z.avail_in = (uInt)lsz;
        do {
            if (ocap - olen < 65536) { uint8_t *np = (uint8_t *)realloc(out, ocap * 2); if (!np) { deflateEnd(&z); free(line); free(out); return cv_fail(err, CV_E_TOO_LARGE, "out of memory"); } out = np; ocap *= 2; }
            z.next_out = out + olen; z.avail_out = (uInt)(ocap - olen);
            zr = deflate(&z, row + 1 == b->h ? Z_FINISH : Z_NO_FLUSH);
            olen = ocap - z.avail_out;
        } while (z.avail_in > 0 || (row + 1 == b->h && zr != Z_STREAM_END && zr == Z_OK));
    }
    deflateEnd(&z);
    free(line);
    write_image_obj_raw(w, num, b->w, b->h, gray ? "DeviceGray" : "DeviceRGB", "FlateDecode", out, olen);
    free(out);
    return CV_OK;
}

cv_code cv_images_to_pdf(const char *const *inputs, int n, const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err) {
    pdfw *w; cv_code rc = CV_OK; int i; size_t nobj = 4 + 3 * (size_t)n, xref_pos;
    layout_t *lay = NULL; size_t k;
    if (n < 1) return cv_fail(err, CV_E_INVALID_REQUEST, "no input images");
    w = (pdfw *)calloc(1, sizeof *w);
    lay = (layout_t *)calloc((size_t)n, sizeof *lay);
    if (!w || !lay) { free(w); free(lay); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
    w->offs = (uint64_t *)calloc(nobj, sizeof(uint64_t)); w->noffs = nobj;
    w->h = CreateFileW(tmp_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (!w->offs || w->h == INVALID_HANDLE_VALUE) {
        rc = cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), NULL, "cannot create output file");
        free(w->offs); free(w); free(lay); return rc;
    }
    pw_write(w, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n", 15);
    pw_obj(w, 1); pw_printf(w, "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    pw_obj(w, 3); pw_printf(w, "<< /Producer (C-onversor) >>\nendobj\n");

    for (i = 0; i < n && rc == CV_OK; i++) {
        size_t base = 4 + 3 * (size_t)i; uint32_t pw_ = 0, ph_ = 0; int orient = 1; double dpi = 96; int passthrough = 0;
        cv_error e2; uint8_t *jbuf = NULL; size_t jn = 0; int comps = 0; uint32_t jw = 0, jh = 0;
        cv_progress(ctx, (double)i / n, "process");
        if (cv_cancelled(ctx)) { rc = cv_fail(err, CV_E_CANCELLED, "cancelled"); break; }
        /* JPEG passthrough candidate? */
        if (o->image.resize.mode == 0) {
            cv_error_clear(&e2);
            if (cv_image_probe(inputs[i], &pw_, &ph_, &orient, &dpi, &e2) == CV_OK && orient == 1 && pw_ <= CV_MAX_SIDE && ph_ <= CV_MAX_SIDE && (uint64_t)pw_ * ph_ <= CV_MAX_PIXELS) {
                if (cv_read_file(inputs[i], (size_t)CV_MAX_IMAGE_FILE, &jbuf, &jn, &e2) == CV_OK) {
                    if (jn > 3 && jbuf[0] == 0xFF && jbuf[1] == 0xD8 && jbuf[2] == 0xFF && jpeg_info(jbuf, jn, &jw, &jh, &comps) &&
                        (comps == 1 || comps == 3) && jw == pw_ && jh == ph_ && jw > 0 && jh > 0)
                        passthrough = 1;
                    else { free(jbuf); jbuf = NULL; }
                }
            }
        }
        if (passthrough) {
            compute_layout(&o->pdf, jw, jh, dpi, &lay[i]);
            write_image_obj_raw(w, base + 2, jw, jh, comps == 1 ? "DeviceGray" : "DeviceRGB", "DCTDecode", jbuf, jn);
            free(jbuf);
        } else {
            cv_bitmap bm;
            if ((rc = cv_image_load(inputs[i], &o->image, 1, &bm, ctx, err)) != CV_OK) break;
            if (bm.has_alpha && ctx) cv_warn(&ctx->warn, "alpha_flattened");
            compute_layout(&o->pdf, bm.w, bm.h, bm.dpi > 0 ? bm.dpi : 96, &lay[i]);
            rc = write_flate_image(w, base + 2, &bm, o->image.background, err);
            cv_bitmap_free(&bm);
            if (rc != CV_OK) break;
        }
        {
            char cs[256]; int cl = _snprintf(cs, sizeof cs - 1, "q %.4f 0 0 %.4f %.4f %.4f cm /Im0 Do Q", lay[i].iw, lay[i].ih, lay[i].x, lay[i].y);
            pw_obj(w, base + 1);
            pw_printf(w, "<< /Length %d >>\nstream\n", cl);
            pw_write(w, cs, (size_t)cl);
            pw_printf(w, "\nendstream\nendobj\n");
        }
        pw_obj(w, base);
        pw_printf(w, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %.4f %.4f] /Resources << /XObject << /Im0 %u 0 R >> /ProcSet [/PDF /ImageB /ImageC] >> /Contents %u 0 R >>\nendobj\n",
                  lay[i].pw, lay[i].ph, (unsigned)(base + 2), (unsigned)(base + 1));
        if (w->failed) { rc = cv_fail_win32(err, CV_E_IO_ERROR, w->werr, NULL, "write failed"); break; }
    }
    if (rc == CV_OK) {
        pw_obj(w, 2);
        pw_printf(w, "<< /Type /Pages /Count %d /Kids [", n);
        for (i = 0; i < n; i++) pw_printf(w, "%u 0 R ", (unsigned)(4 + 3 * (size_t)i));
        pw_printf(w, "] >>\nendobj\n");
        xref_pos = (size_t)w->pos;
        pw_printf(w, "xref\n0 %u\n0000000000 65535 f \n", (unsigned)nobj);
        for (k = 1; k < nobj; k++) pw_printf(w, "%010llu 00000 n \n", (unsigned long long)w->offs[k]);
        pw_printf(w, "trailer\n<< /Size %u /Root 1 0 R /Info 3 0 R >>\nstartxref\n%u\n%%%%EOF\n", (unsigned)nobj, (unsigned)xref_pos);
        pw_flush(w);
        if (w->failed) rc = cv_fail_win32(err, CV_E_IO_ERROR, w->werr, NULL, "write failed");
    }
    CloseHandle(w->h);
    free(w->offs); free(w); free(lay);
    return rc;
}
