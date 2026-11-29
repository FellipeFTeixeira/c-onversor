/* Image decode/encode through Windows Imaging Component (C bindings), plus ICO writer. */

#include "engine.h"
#include <wincodec.h>
#include <propidl.h>
#include <ocidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define HR_FAIL(err, code, hr, what) hr_fail((err), (code), (hr), (what))

static cv_code hr_fail(cv_error *e, cv_code c, HRESULT hr, const char *what) {
    cv_fail(e, c, "%s (HRESULT 0x%08lX)", what, (unsigned long)hr);
    if (e) e->hresult = (long)hr;
    return c;
}

cv_code cv_wic_init_thread(void) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    return (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) ? CV_OK : CV_E_INTERNAL;
}

void cv_bitmap_free(cv_bitmap *b) { free(b->bgra); memset(b, 0, sizeof *b); }

static IWICImagingFactory *make_factory(void) {
    IWICImagingFactory *f = NULL;
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f))) return NULL;
    return f;
}

/* --------------------------------------------------------------- orientation */
static int read_orientation(IWICBitmapFrameDecode *frame) {
    IWICMetadataQueryReader *q = NULL; int o = 1;
    static const WCHAR *names[] = {L"System.Photo.Orientation", L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}", NULL};
    int i;
    if (FAILED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &q)) || !q) return 1;
    for (i = 0; names[i]; i++) {
        PROPVARIANT pv; PropVariantInit(&pv);
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(q, names[i], &pv))) {
            int v = 0;
            if (pv.vt == VT_UI2) v = pv.uiVal; else if (pv.vt == VT_UI1) v = pv.bVal; else if (pv.vt == VT_I4) v = pv.lVal; else if (pv.vt == VT_UI4) v = (int)pv.ulVal;
            PropVariantClear(&pv);
            if (v >= 1 && v <= 8) { o = v; break; }
        }
    }
    IWICMetadataQueryReader_Release(q);
    return o;
}

static int is_cmyk(const GUID *g) {
    return IsEqualGUID(g, &GUID_WICPixelFormat32bppCMYK) || IsEqualGUID(g, &GUID_WICPixelFormat64bppCMYK) ||
           IsEqualGUID(g, &GUID_WICPixelFormat40bppCMYKAlpha) || IsEqualGUID(g, &GUID_WICPixelFormat80bppCMYKAlpha);
}

/* Compute target size for the resize options. Returns 1 if a resize must be done. */
static int compute_resize(const cv_resize *r, UINT w, UINT h, UINT *nw, UINT *nh, cv_warnings *warn) {
    double sx = 1, sy = 1; double ww, hh;
    if (r->mode == 0) return 0;
    if (r->mode == 1) {
        double s = 1e30;
        if (r->width) s = (double)r->width / w;
        if (r->height && (double)r->height / h < s) s = (double)r->height / h;
        sx = sy = s;
    } else if (r->mode == 2) { sx = (double)r->width / w; sy = (double)r->height / h; }
    else if (r->mode == 3) { sx = sy = r->percent / 100.0; }
    if ((sx > 1.0 || sy > 1.0) && !r->allow_upscale) {
        if (r->mode == 1 || r->mode == 3) { cv_warn(warn, "upscale_skipped"); return 0; }
        if (sx > 1.0 || sy > 1.0) { cv_warn(warn, "upscale_skipped"); return 0; }
    }
    ww = floor(w * sx + 0.5); hh = floor(h * sy + 0.5);
    if (r->mode == 2) { ww = r->width; hh = r->height; }
    if (ww < 1) ww = 1;
    if (hh < 1) hh = 1;
    if (ww > CV_MAX_SIDE) ww = CV_MAX_SIDE;
    if (hh > CV_MAX_SIDE) hh = CV_MAX_SIDE;
    while ((uint64_t)ww * (uint64_t)hh > CV_MAX_PIXELS) { ww = floor(ww * 0.9); hh = floor(hh * 0.9); if (ww < 1) ww = 1; if (hh < 1) hh = 1; }
    if ((UINT)ww == w && (UINT)hh == h) return 0;
    *nw = (UINT)ww; *nh = (UINT)hh;
    return 1;
}

/* Takes ownership of `src` (released on return). Produces straight-alpha BGRA. */
static cv_code finish_pipeline(IWICImagingFactory *fac, IWICBitmapSource *src, int orient, const cv_image_opts *o, int apply_resize,
                               cv_bitmap *out, cv_ctx *ctx, cv_error *err) {
    HRESULT hr; UINT w, h; cv_code rc = CV_OK; IWICBitmapSource *cur = src;
    /* to premultiplied BGRA for rotation/scaling */
    {
        IWICFormatConverter *c = NULL;
        hr = IWICImagingFactory_CreateFormatConverter(fac, &c);
        if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize(c, cur, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
        IWICBitmapSource_Release(cur); cur = NULL;
        if (FAILED(hr)) { if (c) IWICFormatConverter_Release(c); return HR_FAIL(err, CV_E_DECODE_FAILED, hr, "pixel format conversion failed"); }
        cur = (IWICBitmapSource *)c;
    }
    if (orient > 1) {
        static const WICBitmapTransformOptions map[9] = {0, 0, WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate180, WICBitmapTransformFlipVertical,
                                                         (WICBitmapTransformOptions)(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal), WICBitmapTransformRotate90,
                                                         (WICBitmapTransformOptions)(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal), WICBitmapTransformRotate270};
        IWICBitmapFlipRotator *fr = NULL;
        hr = IWICImagingFactory_CreateBitmapFlipRotator(fac, &fr);
        if (SUCCEEDED(hr)) hr = IWICBitmapFlipRotator_Initialize(fr, cur, map[orient]);
        IWICBitmapSource_Release(cur); cur = NULL;
        if (FAILED(hr)) { if (fr) IWICBitmapFlipRotator_Release(fr); return HR_FAIL(err, CV_E_DECODE_FAILED, hr, "orientation failed"); }
        cur = (IWICBitmapSource *)fr;
    }
    hr = IWICBitmapSource_GetSize(cur, &w, &h);
    if (FAILED(hr)) { IWICBitmapSource_Release(cur); return HR_FAIL(err, CV_E_DECODE_FAILED, hr, "GetSize failed"); }
    if (apply_resize) {
        UINT nw, nh;
        if (compute_resize(&o->resize, w, h, &nw, &nh, ctx ? &ctx->warn : NULL)) {
            IWICBitmapScaler *sc = NULL;
            hr = IWICImagingFactory_CreateBitmapScaler(fac, &sc);
            if (SUCCEEDED(hr)) hr = IWICBitmapScaler_Initialize(sc, cur, nw, nh, (nw * nh < (uint64_t)w * h) ? WICBitmapInterpolationModeFant : WICBitmapInterpolationModeHighQualityCubic);
            IWICBitmapSource_Release(cur); cur = NULL;
            if (FAILED(hr)) { if (sc) IWICBitmapScaler_Release(sc); return HR_FAIL(err, CV_E_DECODE_FAILED, hr, "resize failed"); }
            cur = (IWICBitmapSource *)sc; w = nw; h = nh;
        }
    }
    /* back to straight alpha and copy out */
    {
        IWICFormatConverter *c = NULL; size_t stride, total; uint8_t *buf;
        hr = IWICImagingFactory_CreateFormatConverter(fac, &c);
        if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize(c, cur, &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
        IWICBitmapSource_Release(cur); cur = NULL;
        if (FAILED(hr)) { if (c) IWICFormatConverter_Release(c); return HR_FAIL(err, CV_E_DECODE_FAILED, hr, "pixel format conversion failed"); }
        if (w == 0 || h == 0 || w > CV_MAX_SIDE || h > CV_MAX_SIDE || (uint64_t)w * h > CV_MAX_PIXELS) {
            IWICFormatConverter_Release(c); return cv_fail(err, CV_E_TOO_LARGE, "image dimensions exceed limits");
        }
        stride = (size_t)w * 4;
        if (h != 0 && stride > SIZE_MAX / h) { IWICFormatConverter_Release(c); return cv_fail(err, CV_E_TOO_LARGE, "image too large"); }
        total = stride * h;
        buf = (uint8_t *)malloc(total);
        if (!buf) { IWICFormatConverter_Release(c); return cv_fail(err, CV_E_TOO_LARGE, "out of memory for image"); }
        hr = IWICFormatConverter_CopyPixels(c, NULL, (UINT)stride, (UINT)total, buf);
        IWICFormatConverter_Release(c);
        if (FAILED(hr)) { free(buf); return HR_FAIL(err, CV_E_DECODE_FAILED, hr, "image data is corrupt or truncated"); }
        out->w = w; out->h = h; out->bgra = buf; out->has_alpha = 0; out->dpi = 96;
        {
            size_t i;
            for (i = 3; i < total; i += 4) if (buf[i] != 255) { out->has_alpha = 1; break; }
        }
    }
    return rc;
}

/* Structural completeness checks (bounds-checked, no pixel decoding). WIC alone accepts some truncated files. */
static int read_at(HANDLE h, uint64_t off, void *buf, DWORD n) {
    LARGE_INTEGER p; DWORD got = 0;
    p.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx(h, p, NULL, FILE_BEGIN)) return 0;
    return ReadFile(h, buf, n, &got, NULL) && got == n;
}

static int file_complete(HANDLE h, uint64_t size, const uint8_t *head, DWORD nhead) {
    if (nhead >= 8 && !memcmp(head, "\x89PNG\r\n\x1a\n", 8)) {
        uint64_t pos = 8; uint8_t ch[8];
        for (;;) {
            uint64_t len;
            if (pos + 12 > size) return 0;
            if (!read_at(h, pos, ch, 8)) return 0;
            len = ((uint64_t)ch[0] << 24) | ((uint64_t)ch[1] << 16) | ((uint64_t)ch[2] << 8) | ch[3];
            if (len > 0x7FFFFFFF || pos + 12 + len > size) return 0;
            if (!memcmp(ch + 4, "IEND", 4)) return 1;
            pos += 12 + len;
        }
    }
    if (nhead >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF) {
        uint8_t tail[4096]; DWORD n = size < sizeof tail ? (DWORD)size : (DWORD)sizeof tail; DWORD i;
        if (!read_at(h, size - n, tail, n)) return 0;
        for (i = 0; i + 1 < n; i++) if (tail[i] == 0xFF && tail[i + 1] == 0xD9) return 1;
        return 0;
    }
    if (nhead >= 6 && !memcmp(head, "GIF8", 4)) {
        uint8_t last = 0;
        if (size < 14 || !read_at(h, size - 1, &last, 1)) return 0;
        return last == 0x3B || last == 0x00;
    }
    return 1;
}

cv_code cv_image_load(const char *path, const cv_image_opts *o, int apply_resize, cv_bitmap *out, cv_ctx *ctx, cv_error *err) {
    cv_code rc = CV_OK; uint64_t fsize; HRESULT hr, ci; IWICImagingFactory *fac = NULL;
    uint8_t head[16]; DWORD got = 0; wchar_t *wp = NULL; int is_webp = 0;
    memset(out, 0, sizeof *out);
    if ((rc = cv_file_size(path, &fsize, err)) != CV_OK) return rc;
    if (fsize > CV_MAX_IMAGE_FILE) { rc = cv_fail(err, CV_E_TOO_LARGE, "image file larger than 512 MiB"); strncpy(err->path, path, sizeof err->path - 1); return rc; }
    wp = cv_wpath(path);
    if (!wp) return cv_fail(err, CV_E_INVALID_REQUEST, "invalid path");
    {
        HANDLE h = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) { DWORD e = GetLastError(); free(wp); return cv_fail_win32(err, CV_E_IO_ERROR, e, path, "cannot open file"); }
        ReadFile(h, head, sizeof head, &got, NULL);
        if (!file_complete(h, fsize, head, got)) { CloseHandle(h); free(wp); return cv_fail(err, CV_E_DECODE_FAILED, "image file is truncated or corrupt"); }
        CloseHandle(h);
        is_webp = got >= 12 && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WEBP", 4);
    }
    ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    fac = make_factory();
    if (!fac) { free(wp); if (SUCCEEDED(ci)) CoUninitialize(); return cv_fail(err, CV_E_INTERNAL, "WIC unavailable"); }

    if (is_webp) {
        uint8_t *buf = NULL; size_t n = 0; cv_bitmap raw = {0}; IWICBitmap *bm = NULL;
        rc = cv_read_file_w(wp, path, (size_t)CV_MAX_IMAGE_FILE, &buf, &n, err);
        if (rc == CV_OK) rc = cv_webp_load(buf, n, &raw, ctx ? &ctx->warn : NULL, err);
        free(buf);
        if (rc == CV_OK) {
            hr = IWICImagingFactory_CreateBitmapFromMemory(fac, raw.w, raw.h, &GUID_WICPixelFormat32bppBGRA, raw.w * 4, (UINT)((size_t)raw.w * raw.h * 4), raw.bgra, &bm);
            cv_bitmap_free(&raw);
            if (FAILED(hr)) rc = HR_FAIL(err, CV_E_DECODE_FAILED, hr, "bitmap creation failed");
            else rc = finish_pipeline(fac, (IWICBitmapSource *)bm, 1, o, apply_resize, out, ctx, err);
        }
    } else {
        IWICBitmapDecoder *dec = NULL; IWICBitmapFrameDecode *frame = NULL; UINT nframes = 1, w = 0, h = 0, fi, best = 0; GUID cont;
        hr = IWICImagingFactory_CreateDecoderFromFilename(fac, wp, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
        if (FAILED(hr)) { rc = HR_FAIL(err, CV_E_DECODE_FAILED, hr, "cannot decode image"); goto cleanup; }
        IWICBitmapDecoder_GetFrameCount(dec, &nframes);
        if (nframes == 0) { rc = cv_fail(err, CV_E_DECODE_FAILED, "image has no frames"); goto cleanup; }
        if (SUCCEEDED(IWICBitmapDecoder_GetContainerFormat(dec, &cont))) {
            if (nframes > 1 && IsEqualGUID(&cont, &GUID_ContainerFormatGif)) cv_warn(ctx ? &ctx->warn : NULL, "animation_flattened");
            else if (nframes > 1 && IsEqualGUID(&cont, &GUID_ContainerFormatTiff)) cv_warn(ctx ? &ctx->warn : NULL, "multipage_flattened");
            else if (nframes > 1 && IsEqualGUID(&cont, &GUID_ContainerFormatIco)) {
                /* ICO: pick the largest entry (bounds are enforced by WIC; we only read sizes) */
                UINT bw = 0;
                for (fi = 0; fi < nframes && fi < 256; fi++) {
                    IWICBitmapFrameDecode *f2 = NULL; UINT fw = 0, fh = 0;
                    if (SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, fi, &f2))) {
                        IWICBitmapFrameDecode_GetSize(f2, &fw, &fh);
                        if (fw > bw && fw <= CV_MAX_SIDE) { bw = fw; best = fi; }
                        IWICBitmapFrameDecode_Release(f2);
                    }
                }
            }
        }
        hr = IWICBitmapDecoder_GetFrame(dec, best, &frame);
        if (FAILED(hr)) { rc = HR_FAIL(err, CV_E_DECODE_FAILED, hr, "cannot read first frame"); goto cleanup; }
        hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
        if (FAILED(hr)) { rc = HR_FAIL(err, CV_E_DECODE_FAILED, hr, "cannot read image size"); goto cleanup; }
        if (w == 0 || h == 0 || w > CV_MAX_SIDE || h > CV_MAX_SIDE || (uint64_t)w * h > CV_MAX_PIXELS) {
            rc = cv_fail(err, CV_E_TOO_LARGE, "image dimensions exceed limits (%ux%u)", w, h);
            goto cleanup;
        }
        {
            int orient = read_orientation(frame);
            IWICBitmapSource *src = (IWICBitmapSource *)frame;
            GUID pf; int icc_present = 0;
            IWICColorContext *cc = NULL; UINT ncc = 0;
            IWICBitmapFrameDecode_AddRef(frame); /* pipeline owns one ref */
            if (o && o->strip_metadata) {
                if (SUCCEEDED(IWICBitmapFrameDecode_GetColorContexts(frame, 0, NULL, &ncc)) && ncc > 0) {
                    if (SUCCEEDED(IWICImagingFactory_CreateColorContext(fac, &cc))) {
                        if (SUCCEEDED(IWICBitmapFrameDecode_GetColorContexts(frame, 1, &cc, &ncc))) {
                            WICColorContextType t = WICColorContextUninitialized;
                            IWICColorContext_GetType(cc, &t);
                            icc_present = (t == WICColorContextProfile);
                        }
                    }
                }
                if (icc_present && SUCCEEDED(IWICBitmapFrameDecode_GetPixelFormat(frame, &pf)) && !is_cmyk(&pf)) {
                    /* convert to sRGB */
                    IWICFormatConverter *bg = NULL; IWICColorContext *srgb = NULL; IWICColorTransform *xf = NULL; int done = 0;
                    if (SUCCEEDED(IWICImagingFactory_CreateFormatConverter(fac, &bg)) &&
                        SUCCEEDED(IWICFormatConverter_Initialize(bg, src, &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)) &&
                        SUCCEEDED(IWICImagingFactory_CreateColorContext(fac, &srgb)) &&
                        SUCCEEDED(IWICColorContext_InitializeFromExifColorSpace(srgb, 1)) &&
                        SUCCEEDED(IWICImagingFactory_CreateColorTransformer(fac, &xf)) &&
                        SUCCEEDED(IWICColorTransform_Initialize(xf, (IWICBitmapSource *)bg, cc, srgb, &GUID_WICPixelFormat32bppBGRA))) {
                        IWICBitmapSource_Release(src);
                        src = (IWICBitmapSource *)xf; xf = NULL; done = 1;
                    }
                    if (xf) IWICColorTransform_Release(xf);
                    if (srgb) IWICColorContext_Release(srgb);
                    if (bg) IWICFormatConverter_Release(bg);
                    if (!done) cv_warn(ctx ? &ctx->warn : NULL, "icc_ignored");
                } else if (icc_present) cv_warn(ctx ? &ctx->warn : NULL, "icc_ignored");
            }
            if (cc) IWICColorContext_Release(cc);
            rc = finish_pipeline(fac, src, orient, o, apply_resize, out, ctx, err);
            if (rc == CV_OK) {
                double dx = 96, dy = 96;
                if (SUCCEEDED(IWICBitmapFrameDecode_GetResolution(frame, &dx, &dy)) && dx >= 1 && dx <= 4800) out->dpi = dx;
            }
        }
    cleanup:
        if (frame) IWICBitmapFrameDecode_Release(frame);
        if (dec) IWICBitmapDecoder_Release(dec);
    }
    IWICImagingFactory_Release(fac);
    free(wp);
    if (SUCCEEDED(ci)) CoUninitialize();
    if (rc == CV_OK && out->dpi <= 0) out->dpi = 96;
    return rc;
}

cv_code cv_image_probe(const char *path, uint32_t *w, uint32_t *h, int *orientation, double *dpi, cv_error *err) {
    HRESULT ci, hr; IWICImagingFactory *fac; IWICBitmapDecoder *dec = NULL; IWICBitmapFrameDecode *fr = NULL; wchar_t *wp = cv_wpath(path);
    cv_code rc = CV_OK; UINT fw = 0, fh = 0; double dx = 96, dy = 96;
    if (!wp) return cv_fail(err, CV_E_INVALID_REQUEST, "invalid path");
    ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    fac = make_factory();
    if (!fac) { free(wp); if (SUCCEEDED(ci)) CoUninitialize(); return cv_fail(err, CV_E_INTERNAL, "WIC unavailable"); }
    hr = IWICImagingFactory_CreateDecoderFromFilename(fac, wp, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
    if (SUCCEEDED(hr)) hr = IWICBitmapDecoder_GetFrame(dec, 0, &fr);
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameDecode_GetSize(fr, &fw, &fh);
    if (FAILED(hr)) rc = HR_FAIL(err, CV_E_DECODE_FAILED, hr, "cannot read image header");
    else {
        *w = fw; *h = fh; *orientation = read_orientation(fr);
        if (SUCCEEDED(IWICBitmapFrameDecode_GetResolution(fr, &dx, &dy)) && dx >= 1 && dx <= 4800) *dpi = dx; else *dpi = 96;
    }
    if (fr) IWICBitmapFrameDecode_Release(fr);
    if (dec) IWICBitmapDecoder_Release(dec);
    IWICImagingFactory_Release(fac); free(wp);
    if (SUCCEEDED(ci)) CoUninitialize();
    return rc;
}

/* ---------------------------------------------------------------- encoding */
static const GUID *container_for(cv_target t) {
    switch (t) {
    case CV_T_PNG: return &GUID_ContainerFormatPng;
    case CV_T_JPG: return &GUID_ContainerFormatJpeg;
    case CV_T_BMP: return &GUID_ContainerFormatBmp;
    case CV_T_GIF: return &GUID_ContainerFormatGif;
    case CV_T_TIFF: return &GUID_ContainerFormatTiff;
    default: return NULL;
    }
}

static void flatten_to_bgr(const cv_bitmap *b, uint32_t bg, uint8_t *dst) {
    size_t n = (size_t)b->w * b->h, i; unsigned br = (bg >> 16) & 255, bgc = (bg >> 8) & 255, bb = bg & 255;
    for (i = 0; i < n; i++) {
        const uint8_t *s = b->bgra + i * 4; unsigned a = s[3];
        if (a == 255) { dst[i * 3] = s[0]; dst[i * 3 + 1] = s[1]; dst[i * 3 + 2] = s[2]; }
        else {
            dst[i * 3] = (uint8_t)((s[0] * a + bb * (255 - a) + 127) / 255);
            dst[i * 3 + 1] = (uint8_t)((s[1] * a + bgc * (255 - a) + 127) / 255);
            dst[i * 3 + 2] = (uint8_t)((s[2] * a + br * (255 - a) + 127) / 255);
        }
    }
}

static HRESULT write_prop(IPropertyBag2 *bag, const WCHAR *name, VARTYPE vt, const VARIANT *v) {
    PROPBAG2 pb; memset(&pb, 0, sizeof pb);
    pb.pstrName = (LPOLESTR)name; pb.vt = vt;
    return IPropertyBag2_Write(bag, 1, &pb, (VARIANT *)v);
}

/* Encode a BGRA bitmap to an IStream with a WIC container encoder. */
static cv_code wic_encode(IWICImagingFactory *fac, IStream *st, cv_target t, const cv_bitmap *b, const cv_image_opts *o, cv_warnings *warn, cv_error *err) {
    IWICBitmapEncoder *enc = NULL; IWICBitmapFrameEncode *fr = NULL; IPropertyBag2 *bag = NULL; HRESULT hr; cv_code rc = CV_OK;
    uint8_t *pix = NULL; size_t stride; int bpp; GUID want; GUID got;
    IWICBitmap *bm = NULL; IWICFormatConverter *conv = NULL; IWICPalette *pal = NULL;
    int gif = (t == CV_T_GIF), flatten = (t == CV_T_JPG || t == CV_T_BMP), use_alpha = b->has_alpha && !flatten;

    if (flatten && b->has_alpha) cv_warn(warn, "alpha_flattened");
    if (t == CV_T_PNG || t == CV_T_TIFF || gif) { want = use_alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR; bpp = use_alpha ? 4 : 3; }
    else { want = GUID_WICPixelFormat24bppBGR; bpp = 3; }
    if (gif) { want = GUID_WICPixelFormat32bppBGRA; bpp = 4; }
    stride = (size_t)b->w * bpp;
    if (bpp == 3) {
        pix = (uint8_t *)malloc(stride * b->h);
        if (!pix) return cv_fail(err, CV_E_TOO_LARGE, "out of memory for image");
        flatten_to_bgr(b, flatten ? o->background : 0xFFFFFF, pix);
        hr = IWICImagingFactory_CreateBitmapFromMemory(fac, b->w, b->h, &want, (UINT)stride, (UINT)(stride * b->h), pix, &bm);
    } else {
        hr = IWICImagingFactory_CreateBitmapFromMemory(fac, b->w, b->h, &want, (UINT)stride, (UINT)(stride * b->h), b->bgra, &bm);
    }
    if (FAILED(hr)) { free(pix); return HR_FAIL(err, CV_E_ENCODE_FAILED, hr, "bitmap creation failed"); }

    hr = IWICImagingFactory_CreateEncoder(fac, container_for(t), NULL, &enc);
    if (FAILED(hr)) { rc = HR_FAIL(err, CV_E_ENCODE_FAILED, hr, "encoder unavailable"); goto out; }
    hr = IWICBitmapEncoder_Initialize(enc, st, WICBitmapEncoderNoCache);
    if (FAILED(hr)) { rc = HR_FAIL(err, CV_E_ENCODE_FAILED, hr, "encoder init failed"); goto out; }
    hr = IWICBitmapEncoder_CreateNewFrame(enc, &fr, &bag);
    if (FAILED(hr)) { rc = HR_FAIL(err, CV_E_ENCODE_FAILED, hr, "cannot create frame"); goto out; }
    if (bag) {
        VARIANT v; VariantInit(&v);
        if (t == CV_T_JPG) { v.vt = VT_R4; v.fltVal = (float)o->quality / 100.0f; write_prop(bag, L"ImageQuality", VT_R4, &v); }
        else if (t == CV_T_TIFF) { v.vt = VT_UI1; v.bVal = 4 /* LZW */; write_prop(bag, L"TiffCompressionMethod", VT_UI1, &v); }
    }
    hr = IWICBitmapFrameEncode_Initialize(fr, bag);
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetSize(fr, b->w, b->h);
    if (gif) {
        GUID f8 = GUID_WICPixelFormat8bppIndexed;
        if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetPixelFormat(fr, &f8);
        if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreatePalette(fac, &pal);
        if (SUCCEEDED(hr)) hr = IWICPalette_InitializeFromBitmap(pal, (IWICBitmapSource *)bm, 256, b->has_alpha);
        if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateFormatConverter(fac, &conv);
        if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)bm, &GUID_WICPixelFormat8bppIndexed, WICBitmapDitherTypeErrorDiffusion, pal, 50.0, WICBitmapPaletteTypeMedianCut);
        if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetPalette(fr, pal);
        if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_WriteSource(fr, (IWICBitmapSource *)conv, NULL);
    } else {
        got = want;
        if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetPixelFormat(fr, &got);
        if (SUCCEEDED(hr) && !IsEqualGUID(&got, &want)) {
            /* encoder prefers a different format: convert */
            hr = IWICImagingFactory_CreateFormatConverter(fac, &conv);
            if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)bm, &got, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
            if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_WriteSource(fr, (IWICBitmapSource *)conv, NULL);
        } else if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_WriteSource(fr, (IWICBitmapSource *)bm, NULL);
    }
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Commit(fr);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Commit(enc);
    if (FAILED(hr)) rc = HR_FAIL(err, CV_E_ENCODE_FAILED, hr, "encoding failed");
out:
    if (pal) IWICPalette_Release(pal);
    if (conv) IWICFormatConverter_Release(conv);
    if (bm) IWICBitmap_Release(bm);
    if (bag) IPropertyBag2_Release(bag);
    if (fr) IWICBitmapFrameEncode_Release(fr);
    if (enc) IWICBitmapEncoder_Release(enc);
    free(pix);
    return rc;
}

/* ICO: PNG-compressed entries. */
static cv_code save_ico(IWICImagingFactory *fac, const cv_bitmap *b, const cv_image_opts *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err) {
    int sizes[8], n = 0, i, side = (int)(b->w > b->h ? b->w : b->h), smallest = 1 << 30;
    uint8_t *square = NULL; size_t sq_stride; uint32_t sq_side = (uint32_t)side; cv_code rc = CV_OK;
    uint8_t **png = NULL; size_t *png_len = NULL; size_t total, off; uint8_t *file = NULL;
    for (i = 0; i < o->n_ico; i++) {
        if (o->ico_sizes[i] < smallest) smallest = o->ico_sizes[i];
        if (o->ico_sizes[i] <= side) sizes[n++] = o->ico_sizes[i];
    }
    if (n == 0) sizes[n++] = smallest;
    /* sort ascending */
    for (i = 1; i < n; i++) { int k = sizes[i], j = i - 1; while (j >= 0 && sizes[j] > k) { sizes[j + 1] = sizes[j]; j--; } sizes[j + 1] = k; }
    sq_stride = (size_t)sq_side * 4;
    if (sq_stride > SIZE_MAX / sq_side) return cv_fail(err, CV_E_TOO_LARGE, "image too large");
    square = (uint8_t *)calloc(sq_side, sq_stride);
    if (!square) return cv_fail(err, CV_E_TOO_LARGE, "out of memory for image");
    {
        uint32_t y, ox = (sq_side - b->w) / 2, oy = (sq_side - b->h) / 2;
        for (y = 0; y < b->h; y++) memcpy(square + (size_t)(y + oy) * sq_stride + (size_t)ox * 4, b->bgra + (size_t)y * b->w * 4, (size_t)b->w * 4);
    }
    png = (uint8_t **)calloc((size_t)n, sizeof *png); png_len = (size_t *)calloc((size_t)n, sizeof *png_len);
    if (!png || !png_len) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto out; }
    for (i = 0; i < n; i++) {
        IWICBitmap *src = NULL; IWICBitmapScaler *sc = NULL; cv_bitmap sb; IStream *ms = NULL; HRESULT hr; HGLOBAL hg = NULL; STATSTG ss;
        uint8_t *px = (uint8_t *)malloc((size_t)sizes[i] * sizes[i] * 4);
        if (!px) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto out; }
        if (sizes[i] == side) memcpy(px, square, (size_t)side * side * 4);
        else {
            hr = S_OK;
            {
                size_t k, cnt = (size_t)sq_side * sq_side; uint8_t *pm = (uint8_t *)malloc(cnt * 4);
                if (!pm) { free(px); rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto out; }
                for (k = 0; k < cnt; k++) { unsigned a = square[k * 4 + 3]; pm[k * 4] = (uint8_t)(square[k * 4] * a / 255); pm[k * 4 + 1] = (uint8_t)(square[k * 4 + 1] * a / 255); pm[k * 4 + 2] = (uint8_t)(square[k * 4 + 2] * a / 255); pm[k * 4 + 3] = (uint8_t)a; }
                hr = IWICImagingFactory_CreateBitmapFromMemory(fac, sq_side, sq_side, &GUID_WICPixelFormat32bppPBGRA, (UINT)sq_stride, (UINT)(sq_stride * sq_side), pm, &src);
                free(pm);
            }
            if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateBitmapScaler(fac, &sc);
            if (SUCCEEDED(hr)) hr = IWICBitmapScaler_Initialize(sc, (IWICBitmapSource *)src, (UINT)sizes[i], (UINT)sizes[i], sizes[i] < side ? WICBitmapInterpolationModeFant : WICBitmapInterpolationModeHighQualityCubic);
            if (SUCCEEDED(hr)) {
                IWICFormatConverter *cv2 = NULL;
                hr = IWICImagingFactory_CreateFormatConverter(fac, &cv2);
                if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize(cv2, (IWICBitmapSource *)sc, &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
                if (SUCCEEDED(hr)) hr = IWICFormatConverter_CopyPixels(cv2, NULL, (UINT)sizes[i] * 4, (UINT)((size_t)sizes[i] * sizes[i] * 4), px);
                if (cv2) IWICFormatConverter_Release(cv2);
            }
            if (sc) IWICBitmapScaler_Release(sc);
            if (src) IWICBitmap_Release(src);
            if (FAILED(hr)) { free(px); rc = HR_FAIL(err, CV_E_ENCODE_FAILED, hr, "ICO resize failed"); goto out; }
        }
        sb.w = (uint32_t)sizes[i]; sb.h = (uint32_t)sizes[i]; sb.bgra = px; sb.has_alpha = 1;
        hr = CreateStreamOnHGlobal(NULL, TRUE, &ms);
        if (FAILED(hr)) { free(px); rc = HR_FAIL(err, CV_E_ENCODE_FAILED, hr, "memory stream failed"); goto out; }
        rc = wic_encode(fac, ms, CV_T_PNG, &sb, o, ctx ? &ctx->warn : NULL, err);
        free(px);
        if (rc == CV_OK) {
            memset(&ss, 0, sizeof ss);
            IStream_Stat(ms, &ss, STATFLAG_NONAME);
            if (SUCCEEDED(GetHGlobalFromStream(ms, &hg)) && hg && ss.cbSize.QuadPart > 0 && ss.cbSize.QuadPart < 0x7FFFFFFF) {
                void *p = GlobalLock(hg);
                png_len[i] = (size_t)ss.cbSize.QuadPart;
                png[i] = (uint8_t *)malloc(png_len[i]);
                if (p && png[i]) memcpy(png[i], p, png_len[i]); else rc = cv_fail(err, CV_E_INTERNAL, "out of memory");
                if (p) GlobalUnlock(hg);
            } else rc = cv_fail(err, CV_E_ENCODE_FAILED, "PNG encoding produced no data");
        }
        IStream_Release(ms);
        if (rc != CV_OK) goto out;
    }
    total = 6 + 16 * (size_t)n;
    for (i = 0; i < n; i++) total += png_len[i];
    if (total > 0x7FFFFFFF) { rc = cv_fail(err, CV_E_TOO_LARGE, "ICO too large"); goto out; }
    file = (uint8_t *)malloc(total);
    if (!file) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto out; }
    memset(file, 0, 6 + 16 * (size_t)n);
    file[2] = 1; file[4] = (uint8_t)n;
    off = 6 + 16 * (size_t)n;
    for (i = 0; i < n; i++) {
        uint8_t *e = file + 6 + 16 * i;
        e[0] = (uint8_t)(sizes[i] >= 256 ? 0 : sizes[i]); e[1] = e[0]; e[4] = 1; e[6] = 32;
        e[8] = (uint8_t)(png_len[i] & 255); e[9] = (uint8_t)((png_len[i] >> 8) & 255); e[10] = (uint8_t)((png_len[i] >> 16) & 255); e[11] = (uint8_t)((png_len[i] >> 24) & 255);
        e[12] = (uint8_t)(off & 255); e[13] = (uint8_t)((off >> 8) & 255); e[14] = (uint8_t)((off >> 16) & 255); e[15] = (uint8_t)((off >> 24) & 255);
        memcpy(file + off, png[i], png_len[i]); off += png_len[i];
    }
    rc = cv_write_file_w(tmp_w, file, total, err);
out:
    if (png) { for (i = 0; i < n; i++) free(png[i]); }
    free(png); free(png_len); free(square); free(file);
    return rc;
}

cv_code cv_image_save(const cv_bitmap *b, cv_target target, const cv_image_opts *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err) {
    cv_code rc; HRESULT ci; IWICImagingFactory *fac; IWICStream *ws = NULL; HRESULT hr;
    if (!o->strip_metadata && ctx) cv_warn(&ctx->warn, "metadata_not_copied");
    if (o->quality < 100 && target == CV_T_JPG && ctx) { /* lossy by nature; no warning needed for jpg->jpg */ }
    if (target == CV_T_WEBP) return cv_webp_save(b, o, tmp_w, err);
    ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    fac = make_factory();
    if (!fac) { if (SUCCEEDED(ci)) CoUninitialize(); return cv_fail(err, CV_E_INTERNAL, "WIC unavailable"); }
    if (target == CV_T_ICO) rc = save_ico(fac, b, o, tmp_w, ctx, err);
    else {
        hr = IWICImagingFactory_CreateStream(fac, &ws);
        if (SUCCEEDED(hr)) hr = IWICStream_InitializeFromFilename(ws, tmp_w, GENERIC_WRITE);
        if (FAILED(hr)) rc = HR_FAIL(err, CV_E_IO_ERROR, hr, "cannot create output file");
        else rc = wic_encode(fac, (IStream *)ws, target, b, o, ctx ? &ctx->warn : NULL, err);
        if (ws) IWICStream_Release(ws);
    }
    IWICImagingFactory_Release(fac);
    if (SUCCEEDED(ci)) CoUninitialize();
    return rc;
}
