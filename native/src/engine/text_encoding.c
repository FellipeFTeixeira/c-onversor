/* Text decoding/encoding (UTF-8/16, windows-1252, ISO-8859-1) and line-ending normalisation. */
#include "engine.h"
#include <stdlib.h>
#include <string.h>

/* Strict UTF-8 validation (rejects overlongs, surrogates, > U+10FFFF). */
static int utf8_valid(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= n || (s[i + 1] & 0xC0) != 0x80) return 0;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= n || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80) return 0;
            if (c == 0xE0 && s[i + 1] < 0xA0) return 0;
            if (c == 0xED && s[i + 1] > 0x9F) return 0;
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= n || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80 || (s[i + 3] & 0xC0) != 0x80) return 0;
            if (c == 0xF0 && s[i + 1] < 0x90) return 0;
            if (c == 0xF4 && s[i + 1] > 0x8F) return 0;
            i += 4;
        } else return 0;
    }
    return 1;
}

static cv_code wide_to_utf8(const wchar_t *w, size_t nw, char **out, size_t *outn, cv_error *err) {
    int n; char *u;
    if (nw == 0) { u = (char *)malloc(1); if (!u) return cv_fail(err, CV_E_INTERNAL, "out of memory"); u[0] = 0; *out = u; *outn = 0; return CV_OK; }
    if (nw > 0x7FFFFFFF / 4) return cv_fail(err, CV_E_TOO_LARGE, "text too large");
    n = WideCharToMultiByte(CP_UTF8, 0, w, (int)nw, NULL, 0, NULL, NULL);
    if (n <= 0) return cv_fail(err, CV_E_DECODE_FAILED, "text conversion failed");
    u = (char *)malloc((size_t)n + 1);
    if (!u) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    WideCharToMultiByte(CP_UTF8, 0, w, (int)nw, u, n, NULL, NULL);
    u[n] = 0;
    *out = u; *outn = (size_t)n;
    return CV_OK;
}

cv_code cv_decode_text(const uint8_t *buf, size_t n, int src, char **utf8, size_t *utf8_len, cv_warnings *warn, cv_error *err) {
    int enc = src;
    size_t skip = 0;
    if (n > 0x7FFFFFFF) return cv_fail(err, CV_E_TOO_LARGE, "text too large");
    if (src == CV_ENC_AUTO || src == CV_ENC_UTF8 || src == CV_ENC_UTF8_BOM || src == CV_ENC_UTF16LE || src == CV_ENC_UTF16BE) {
        if (n >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) { if (src == CV_ENC_AUTO || src <= CV_ENC_UTF8_BOM) { enc = CV_ENC_UTF8; skip = 3; } }
        else if (n >= 2 && buf[0] == 0xFF && buf[1] == 0xFE) { if (src == CV_ENC_AUTO || src == CV_ENC_UTF16LE) { enc = CV_ENC_UTF16LE; skip = 2; } }
        else if (n >= 2 && buf[0] == 0xFE && buf[1] == 0xFF) { if (src == CV_ENC_AUTO || src == CV_ENC_UTF16BE) { enc = CV_ENC_UTF16BE; skip = 2; } }
    }
    if (enc == CV_ENC_AUTO) {
        if (utf8_valid(buf, n)) enc = CV_ENC_UTF8;
        else { enc = CV_ENC_CP1252; cv_warn(warn, "encoding_fallback"); }
    }
    if (enc == CV_ENC_UTF8_BOM) enc = CV_ENC_UTF8;
    buf += skip; n -= skip;

    if (enc == CV_ENC_UTF8) {
        char *u = (char *)malloc(n + 1);
        if (!u) return cv_fail(err, CV_E_INTERNAL, "out of memory");
        memcpy(u, buf, n); u[n] = 0;
        *utf8 = u; *utf8_len = n;
        return CV_OK;
    }
    if (enc == CV_ENC_UTF16LE || enc == CV_ENC_UTF16BE) {
        size_t nw = n / 2, i; wchar_t *w; cv_code rc;
        w = (wchar_t *)malloc((nw + 1) * sizeof(wchar_t));
        if (!w) return cv_fail(err, CV_E_INTERNAL, "out of memory");
        for (i = 0; i < nw; i++) w[i] = (wchar_t)(enc == CV_ENC_UTF16LE ? (buf[2 * i] | (buf[2 * i + 1] << 8)) : ((buf[2 * i] << 8) | buf[2 * i + 1]));
        rc = wide_to_utf8(w, nw, utf8, utf8_len, err);
        free(w);
        return rc;
    }
    /* single byte code pages */
    {
        UINT cp = enc == CV_ENC_LATIN1 ? 28591 : 1252; int nw; wchar_t *w; cv_code rc;
        if (n == 0) return wide_to_utf8(L"", 0, utf8, utf8_len, err);
        nw = MultiByteToWideChar(cp, 0, (const char *)buf, (int)n, NULL, 0);
        if (nw <= 0) return cv_fail(err, CV_E_DECODE_FAILED, "text decoding failed");
        w = (wchar_t *)malloc((size_t)nw * sizeof(wchar_t));
        if (!w) return cv_fail(err, CV_E_INTERNAL, "out of memory");
        MultiByteToWideChar(cp, 0, (const char *)buf, (int)n, w, nw);
        rc = wide_to_utf8(w, (size_t)nw, utf8, utf8_len, err);
        free(w);
        return rc;
    }
}

void cv_normalize_eol_utf8(const char *in, size_t n, int eol, char **out, size_t *outn) {
    size_t i, o = 0; char *r;
    r = (char *)malloc(n * 2 + 2);
    if (!r) { *out = NULL; *outn = 0; return; }
    if (eol == CV_EOL_KEEP) { memcpy(r, in, n); r[n] = 0; *out = r; *outn = n; return; }
    for (i = 0; i < n; i++) {
        char c = in[i];
        if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < n && in[i + 1] == '\n') i++;
            if (eol == CV_EOL_LF) r[o++] = '\n';
            else if (eol == CV_EOL_CR) r[o++] = '\r';
            else { r[o++] = '\r'; r[o++] = '\n'; }
        } else r[o++] = c;
    }
    r[o] = 0;
    *out = r; *outn = o;
}

cv_code cv_encode_text(const char *utf8, size_t n, int enc, int eol, uint8_t **out, size_t *outn, cv_warnings *warn, cv_error *err) {
    char *norm = NULL; size_t nn = 0; uint8_t *r = NULL;
    if (n > 0x7FFFFFFF) return cv_fail(err, CV_E_TOO_LARGE, "text too large");
    cv_normalize_eol_utf8(utf8, n, eol, &norm, &nn);
    if (!norm) return cv_fail(err, CV_E_INTERNAL, "out of memory");
    if (enc == CV_ENC_UTF8 || enc == CV_ENC_UTF8_BOM) {
        size_t b = enc == CV_ENC_UTF8_BOM ? 3 : 0;
        r = (uint8_t *)malloc(nn + b + 1);
        if (!r) { free(norm); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
        if (b) { r[0] = 0xEF; r[1] = 0xBB; r[2] = 0xBF; }
        memcpy(r + b, norm, nn);
        *out = r; *outn = nn + b;
        free(norm);
        return CV_OK;
    }
    {
        int nw = 0; wchar_t *w = NULL;
        if (nn) {
            nw = MultiByteToWideChar(CP_UTF8, 0, norm, (int)nn, NULL, 0);
            if (nw <= 0) { free(norm); return cv_fail(err, CV_E_ENCODE_FAILED, "text conversion failed"); }
        }
        w = (wchar_t *)malloc(((size_t)nw + 1) * sizeof(wchar_t));
        if (!w) { free(norm); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
        if (nw) MultiByteToWideChar(CP_UTF8, 0, norm, (int)nn, w, nw);
        free(norm);
        if (enc == CV_ENC_UTF16LE || enc == CV_ENC_UTF16BE) {
            int i; r = (uint8_t *)malloc(((size_t)nw + 1) * 2);
            if (!r) { free(w); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
            if (enc == CV_ENC_UTF16LE) { r[0] = 0xFF; r[1] = 0xFE; } else { r[0] = 0xFE; r[1] = 0xFF; }
            for (i = 0; i < nw; i++) {
                if (enc == CV_ENC_UTF16LE) { r[2 + 2 * i] = (uint8_t)(w[i] & 0xFF); r[3 + 2 * i] = (uint8_t)(w[i] >> 8); }
                else { r[2 + 2 * i] = (uint8_t)(w[i] >> 8); r[3 + 2 * i] = (uint8_t)(w[i] & 0xFF); }
            }
            *out = r; *outn = ((size_t)nw + 1) * 2;
            free(w);
            return CV_OK;
        }
        {
            UINT cp = enc == CV_ENC_LATIN1 ? 28591 : 1252; BOOL used = FALSE; int nb = 0;
            if (nw) {
                nb = WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, w, nw, NULL, 0, "?", &used);
                if (nb <= 0) { free(w); return cv_fail(err, CV_E_ENCODE_FAILED, "text conversion failed"); }
            }
            r = (uint8_t *)malloc((size_t)nb + 1);
            if (!r) { free(w); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
            used = FALSE;
            if (nw) WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, w, nw, (char *)r, nb, "?", &used);
            free(w);
            if (used) cv_warn(warn, "lossy_encoding");
            *out = r; *outn = (size_t)nb;
            return CV_OK;
        }
    }
}

cv_code cv_text_convert(const char *input, const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err) {
    uint8_t *buf = NULL, *enc = NULL; size_t n = 0, en = 0, un = 0; char *u = NULL; cv_code rc;
    cv_progress(ctx, 0.1, "decode");
    if ((rc = cv_read_file(input, (size_t)CV_MAX_DATA_FILE, &buf, &n, err)) != CV_OK) return rc;
    rc = cv_decode_text(buf, n, o->text.source_encoding, &u, &un, ctx ? &ctx->warn : NULL, err);
    free(buf);
    if (rc != CV_OK) return rc;
    if (cv_cancelled(ctx)) { free(u); return cv_fail(err, CV_E_CANCELLED, "cancelled"); }
    cv_progress(ctx, 0.5, "encode");
    rc = cv_encode_text(u, un, o->text.encoding, o->text.eol, &enc, &en, ctx ? &ctx->warn : NULL, err);
    free(u);
    if (rc != CV_OK) return rc;
    cv_progress(ctx, 0.9, "write");
    rc = cv_write_file_w(tmp_w, enc, en, err);
    free(enc);
    return rc;
}
