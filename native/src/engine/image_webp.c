/* WebP decode/encode through libwebp. */
#include "engine.h"
#include <webp/decode.h>
#include <webp/encode.h>
#include <webp/demux.h>
#include <stdlib.h>
#include <string.h>

cv_code cv_webp_load(const uint8_t *buf, size_t n, cv_bitmap *out, cv_warnings *w, cv_error *err) {
    WebPBitstreamFeatures f; uint8_t *px = NULL; size_t total; int width = 0, height = 0;
    memset(out, 0, sizeof *out);
    if (WebPGetFeatures(buf, n, &f) != VP8_STATUS_OK) return cv_fail(err, CV_E_DECODE_FAILED, "invalid WebP data");
    if (f.width <= 0 || f.height <= 0 || (unsigned)f.width > CV_MAX_SIDE || (unsigned)f.height > CV_MAX_SIDE ||
        (uint64_t)f.width * (uint64_t)f.height > CV_MAX_PIXELS)
        return cv_fail(err, CV_E_TOO_LARGE, "image dimensions exceed limits");
    total = (size_t)f.width * (size_t)f.height * 4;
    if (f.has_animation) {
        WebPData data; WebPAnimDecoderOptions opt; WebPAnimDecoder *dec; uint8_t *frame = NULL; int ts = 0;
        data.bytes = buf; data.size = n;
        if (!WebPAnimDecoderOptionsInit(&opt)) return cv_fail(err, CV_E_INTERNAL, "libwebp init failed");
        opt.color_mode = MODE_BGRA; opt.use_threads = 0;
        dec = WebPAnimDecoderNew(&data, &opt);
        if (!dec) return cv_fail(err, CV_E_DECODE_FAILED, "invalid animated WebP");
        if (!WebPAnimDecoderGetNext(dec, &frame, &ts) || !frame) { WebPAnimDecoderDelete(dec); return cv_fail(err, CV_E_DECODE_FAILED, "cannot decode WebP frame"); }
        px = (uint8_t *)malloc(total);
        if (px) memcpy(px, frame, total);
        WebPAnimDecoderDelete(dec);
        cv_warn(w, "animation_flattened");
        width = f.width; height = f.height;
    } else {
        uint8_t *d = WebPDecodeBGRA(buf, n, &width, &height);
        if (!d) return cv_fail(err, CV_E_DECODE_FAILED, "cannot decode WebP");
        total = (size_t)width * (size_t)height * 4;
        px = (uint8_t *)malloc(total);
        if (px) memcpy(px, d, total);
        WebPFree(d);
    }
    if (!px) return cv_fail(err, CV_E_TOO_LARGE, "out of memory for image");
    out->w = (uint32_t)width; out->h = (uint32_t)height; out->bgra = px;
    { size_t i; for (i = 3; i < total; i += 4) if (px[i] != 255) { out->has_alpha = 1; break; } }
    return CV_OK;
}

cv_code cv_webp_save(const cv_bitmap *b, const cv_image_opts *o, const wchar_t *tmp_w, cv_error *err) {
    uint8_t *outbuf = NULL; size_t sz; cv_code rc;
    if (b->w > 16383 || b->h > 16383) return cv_fail(err, CV_E_ENCODE_FAILED, "image too large for WebP (max 16383 px per side)");
    if (o->lossless) sz = WebPEncodeLosslessBGRA(b->bgra, (int)b->w, (int)b->h, (int)b->w * 4, &outbuf);
    else sz = WebPEncodeBGRA(b->bgra, (int)b->w, (int)b->h, (int)b->w * 4, (float)o->quality, &outbuf);
    if (!sz || !outbuf) return cv_fail(err, CV_E_ENCODE_FAILED, "WebP encoding failed");
    rc = cv_write_file_w(tmp_w, outbuf, sz, err);
    WebPFree(outbuf);
    return rc;
}
