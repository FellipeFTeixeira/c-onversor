/* PDF tools - byte buffer, geometry, Windows-1252 conversion and the Helvetica AFM width table. */
#include "pdf_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* ------------------------------------------------------------ byte buffer */
void pdf_buf_init(pdf_buf *b) { memset(b, 0, sizeof *b); }
void pdf_buf_free(pdf_buf *b) { free(b->p); memset(b, 0, sizeof *b); }

int pdf_buf_put(pdf_buf *b, const void *data, size_t n) {
    if (b->oom) return 0;
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 4096; char *np;
        while (nc < b->len + n + 1) {
            if (nc > ((size_t)-1) / 2) { b->oom = 1; return 0; }
            nc *= 2;
        }
        np = (char *)realloc(b->p, nc);
        if (!np) { b->oom = 1; return 0; }
        b->p = np; b->cap = nc;
    }
    if (n) memcpy(b->p + b->len, data, n);
    b->len += n;
    b->p[b->len] = 0;
    return 1;
}

int pdf_buf_puts(pdf_buf *b, const char *s) { return pdf_buf_put(b, s, strlen(s)); }

int pdf_buf_num(pdf_buf *b, double v) {
    char t[48]; int n = 0; long long q, ip, fp; int neg = 0;
    if (!(v == v) || v > 1e12 || v < -1e12) v = 0;          /* NaN / absurd values */
    q = (long long)floor(fabs(v) * 10000.0 + 0.5);
    neg = v < 0 && q != 0;
    ip = q / 10000; fp = q % 10000;
    if (neg) t[n++] = '-';
    n += _snprintf(t + n, sizeof t - (size_t)n - 1, "%lld", ip);
    if (fp) {
        char f[8]; int fl;
        _snprintf(f, sizeof f - 1, "%04lld", fp); f[4] = 0;
        fl = 4; while (fl > 0 && f[fl - 1] == '0') fl--;
        t[n++] = '.'; memcpy(t + n, f, (size_t)fl); n += fl;
    }
    return pdf_buf_put(b, t, (size_t)n);
}

int pdf_buf_nums_op(pdf_buf *b, const double *v, int n, const char *op) {
    int i, ok = 1;
    for (i = 0; i < n; i++) { ok &= pdf_buf_num(b, v[i]); ok &= pdf_buf_put(b, " ", 1); }
    ok &= pdf_buf_puts(b, op);
    ok &= pdf_buf_put(b, "\n", 1);
    return ok;
}

int pdf_buf_pdfstr(pdf_buf *b, const uint8_t *s, size_t n) {
    size_t i; int ok = pdf_buf_put(b, "(", 1);
    for (i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c == '(' || c == ')' || c == '\\') { char t[2]; t[0] = '\\'; t[1] = (char)c; ok &= pdf_buf_put(b, t, 2); }
        else if (c < 32 || c > 126) { char t[8]; _snprintf(t, sizeof t - 1, "\\%03o", (unsigned)c); t[7] = 0; ok &= pdf_buf_puts(b, t); }
        else { char t = (char)c; ok &= pdf_buf_put(b, &t, 1); }
    }
    ok &= pdf_buf_put(b, ")", 1);
    return ok;
}

int pdf_deflate(const void *in, size_t n, uint8_t **out, size_t *outn) {
    uLongf cap; uint8_t *o;
    *out = NULL; *outn = 0;
    if (n > 0xFFFFFFF0u / 2) return 0;
    cap = compressBound((uLong)n);
    o = (uint8_t *)malloc(cap ? cap : 1);
    if (!o) return 0;
    if (compress2(o, &cap, (const Bytef *)in, (uLong)n, 6) != Z_OK) { free(o); return 0; }
    *out = o; *outn = cap;
    return 1;
}

/* --------------------------------------------------------------- geometry */
void pdf_vbox_display_size(const pdf_vbox *b, double *w, double *h) {
    double W = b->urx - b->llx, H = b->ury - b->lly;
    if (b->rot == 90 || b->rot == 270) { *w = H; *h = W; } else { *w = W; *h = H; }
}

void pdf_display_matrix(const pdf_vbox *b, double m[6]) {
    switch (b->rot) {
    case 90:  m[0] = 0;  m[1] = 1;  m[2] = 1;  m[3] = 0;  m[4] = b->llx; m[5] = b->lly; break;
    case 180: m[0] = -1; m[1] = 0;  m[2] = 0;  m[3] = 1;  m[4] = b->urx; m[5] = b->lly; break;
    case 270: m[0] = 0;  m[1] = -1; m[2] = -1; m[3] = 0;  m[4] = b->urx; m[5] = b->ury; break;
    default:  m[0] = 1;  m[1] = 0;  m[2] = 0;  m[3] = -1; m[4] = b->llx; m[5] = b->ury; break;
    }
}

void pdf_display_to_user(const pdf_vbox *b, double x, double y, double *X, double *Y) {
    double m[6];
    pdf_display_matrix(b, m);
    *X = m[0] * x + m[2] * y + m[4];
    *Y = m[1] * x + m[3] * y + m[5];
}

/* ------------------------------------------------------------ text metrics */
double pdf_font_ascent(int family) { return family == PDF_FONT_TIMES ? 0.891 : family == PDF_FONT_COURIER ? 0.833 : 0.905; }
double pdf_font_descent(int family) { return family == PDF_FONT_TIMES ? 0.216 : family == PDF_FONT_COURIER ? 0.300 : 0.212; }

double pdf_text_baseline(int family, double y, double size, int i) {
    double asc = pdf_font_ascent(family), desc = pdf_font_descent(family);
    return y + ((1.2 - (asc + desc)) / 2.0 + asc + 1.2 * (double)i) * size;
}

/* Helvetica AFM advance widths for the Windows-1252 code page (WinAnsiEncoding), bytes 32..255. */
static const short k_helv[224] = {
    /* 32 */ 278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
    /* 48 */ 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
    /* 64 */ 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
    /* 80 */ 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
    /* 96 */ 333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
    /* 112 */ 556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584, 0,
    /* 128 */ 556, 0, 222, 556, 333, 1000, 556, 556, 333, 1000, 667, 333, 1000, 0, 611, 0,
    /* 144 */ 0, 222, 222, 333, 333, 350, 556, 1000, 333, 1000, 500, 333, 944, 0, 500, 667,
    /* 160 */ 278, 333, 556, 556, 556, 556, 260, 556, 333, 737, 370, 556, 584, 333, 737, 333,
    /* 176 */ 400, 584, 333, 333, 333, 556, 537, 278, 333, 333, 365, 556, 834, 834, 834, 611,
    /* 192 */ 667, 667, 667, 667, 667, 667, 1000, 722, 667, 667, 667, 667, 278, 278, 278, 278,
    /* 208 */ 722, 722, 778, 778, 778, 778, 778, 584, 778, 722, 722, 722, 722, 667, 667, 611,
    /* 224 */ 556, 556, 556, 556, 556, 556, 889, 500, 556, 556, 556, 556, 278, 278, 278, 278,
    /* 240 */ 556, 556, 556, 556, 556, 556, 556, 584, 611, 556, 556, 556, 556, 500, 556, 500
};

int pdf_helv_width(uint8_t c) { return c < 32 ? 0 : k_helv[c - 32]; }

double pdf_helv_text_width(const uint8_t *s, size_t n, double size) {
    size_t i; double w = 0;
    for (i = 0; i < n; i++) w += pdf_helv_width(s[i]);
    return w * size / 1000.0;
}

uint8_t *pdf_utf8_to_cp1252(const char *utf8, size_t n, size_t *outn, int *replaced) {
    uint8_t *o = (uint8_t *)malloc(n + 1); size_t i = 0, k = 0;
    if (!o) { *outn = 0; return NULL; }
    while (i < n) {
        uint8_t c = (uint8_t)utf8[i]; uint32_t cp; int len;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { cp = 0xFFFFFFFFu; len = 1; }
        if (len > 1 && cp != 0xFFFFFFFFu) {
            int j;
            if (i + (size_t)len > n) cp = 0xFFFFFFFFu, len = 1;
            else {
                for (j = 1; j < len; j++) {
                    uint8_t cc = (uint8_t)utf8[i + (size_t)j];
                    if ((cc & 0xC0) != 0x80) { cp = 0xFFFFFFFFu; len = 1; break; }
                    cp = (cp << 6) | (cc & 0x3F);
                }
                if (len > 1 && ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) ||
                                cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))) { cp = 0xFFFFFFFFu; len = 1; }
            }
        }
        i += (size_t)len;
        if (cp == 0xFFFFFFFFu) { o[k++] = '?'; if (replaced) *replaced = 1; continue; }
        if (cp < 0x20 || cp == 0x7F) { o[k++] = ' '; continue; }
        if (cp < 0x80) { o[k++] = (uint8_t)cp; continue; }
        {
            wchar_t w[2]; int wn = 0; char out[4]; BOOL used = FALSE; int r;
            if (cp >= 0x10000) { cp -= 0x10000; w[0] = (wchar_t)(0xD800 + (cp >> 10)); w[1] = (wchar_t)(0xDC00 + (cp & 0x3FF)); wn = 2; }
            else { w[0] = (wchar_t)cp; wn = 1; }
            r = WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, w, wn, out, 4, "?", &used);
            if (r == 1 && !used) {
                uint8_t b = (uint8_t)out[0];
                if (b == 0x81 || b == 0x8D || b == 0x8F || b == 0x90 || b == 0x9D) { o[k++] = '?'; if (replaced) *replaced = 1; }
                else o[k++] = b;
            } else { o[k++] = '?'; if (replaced) *replaced = 1; }
        }
    }
    *outn = k;
    return o;
}

/* ------------------------------------------------------------------ arrow */
int pdf_arrow_geometry(double fx, double fy, double tx, double ty, double sw, pdf_arrow *o) {
    double dx = tx - fx, dy = ty - fy, len = sqrt(dx * dx + dy * dy), L, ux, uy, bx, by, hw;
    memset(o, 0, sizeof *o);
    if (!(len > 1e-9)) return 0;
    L = 4.0 * sw; if (L < 8.0) L = 8.0;
    ux = dx / len; uy = dy / len;
    if (len < L) { L = len; o->has_shaft = 0; }
    else o->has_shaft = 1;
    bx = tx - ux * L; by = ty - uy * L;
    hw = 0.5 * L;
    o->head_len = L;
    o->shaft[0] = fx; o->shaft[1] = fy; o->shaft[2] = bx; o->shaft[3] = by;
    o->head[0] = tx; o->head[1] = ty;
    o->head[2] = bx - uy * hw; o->head[3] = by + ux * hw;
    o->head[4] = bx + uy * hw; o->head[5] = by - ux * hw;
    return 1;
}
