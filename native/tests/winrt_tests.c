/* Windows Runtime bridge tests: PDF rendering (Windows.Data.Pdf) and OCR (Windows.Media.Ocr).
 * Runs with the repository root as working directory; inputs live in native/tests/data
 * (regenerate with native/tests/data/make_data.py). */
#include "cv_winrt.h"
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int g_fail, g_checks;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define DATA "native/tests/data/"

/* Defined by the bridge, declared here because cv_winrt.h is lead-owned. Ends the process without DLL detach. */
void cv_winrt_exit_process(int code);

static const uint8_t *px(const uint8_t *bgra, int w, int x, int y) { return bgra + ((size_t)y * w + x) * 4; }
static int is_dark(const uint8_t *p) { return p[0] < 80 && p[1] < 80 && p[2] < 80; }
static int is_white(const uint8_t *p) { return p[0] > 245 && p[1] > 245 && p[2] > 245 && p[3] == 255; }

static int b64val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
/* Returns decoded length, or -1 on a bad character. */
static long b64decode(const char *s, uint8_t *out) {
    long n = 0; unsigned acc = 0; int bits = 0;
    for (; *s && *s != '='; s++) {
        int v = b64val((unsigned char)*s);
        if (v < 0) return -1;
        acc = (acc << 6) | (unsigned)v; bits += 6;
        if (bits >= 8) { bits -= 8; out[n++] = (uint8_t)((acc >> bits) & 255); }
    }
    return n;
}

static void test_caps(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = cv_winrt_ocr_caps_json(d); char *js; int found = 0;
    yyjson_mut_doc_set_root(d, o);
    js = yyjson_mut_write(d, 0, NULL);
    CHECK(js != NULL, "caps json");
    if (js) {
        yyjson_doc *doc = yyjson_read(js, strlen(js), 0); yyjson_val *r = yyjson_doc_get_root(doc), *langs, *l; size_t i, max;
        printf("caps: %s\n", js);
        CHECK(yyjson_is_bool(yyjson_obj_get(r, "available")), "available is a bool");
        langs = yyjson_obj_get(r, "languages");
        CHECK(yyjson_is_arr(langs), "languages is an array");
        yyjson_arr_foreach(langs, i, max, l) {
            const char *t = yyjson_get_str(yyjson_obj_get(l, "tag"));
            CHECK(yyjson_is_str(yyjson_obj_get(l, "name")), "language name");
            if (t && !_stricmp(t, "pt-BR")) found = 1;
        }
        CHECK(found, "pt-BR listed");
        CHECK(yyjson_obj_get(r, "default") != NULL, "default key present");
        yyjson_doc_free(doc);
        free(js);
    }
    yyjson_mut_doc_free(d);
}

static void test_render_bgra(void) {
    const cv_pdf_services *s = cv_winrt_services(); uint8_t *bgra = NULL; int w = 0, h = 0; cv_error e; cv_code rc;
    CHECK(s && s->render_bgra && s->ocr, "services table");
    rc = s->render_bgra(s->user, DATA "three_pages.pdf", 0, 800, &bgra, &w, &h, &e);
    CHECK(rc == CV_OK, "render page 0: %s", rc ? e.message : "");
    if (rc == CV_OK) {
        /* page 0 is a 600x800 image: aspect 4/3 -> 1067 px at width 800 */
        CHECK(w == 800 && h >= 1066 && h <= 1068, "size %dx%d", w, h);
        CHECK(is_dark(px(bgra, w, 200, 200)), "dark block pixel (%d,%d,%d)", px(bgra, w, 200, 200)[0], px(bgra, w, 200, 200)[1], px(bgra, w, 200, 200)[2]);
        CHECK(is_white(px(bgra, w, 700, 1000)), "blank pixel is white");
        CHECK(is_white(px(bgra, w, 799, 0)) && is_white(px(bgra, w, 0, h - 1)), "corners are white");
        free(bgra);
    }
    rc = s->render_bgra(s->user, DATA "three_pages.pdf", 1, 800, &bgra, &w, &h, &e);   /* 800x600 landscape */
    CHECK(rc == CV_OK && w == 800 && h >= 599 && h <= 601, "landscape page size %dx%d", w, h);
    if (rc == CV_OK) free(bgra);
    rc = s->render_bgra(s->user, DATA "three_pages.pdf", 2, 400, &bgra, &w, &h, &e);   /* 500x500 */
    CHECK(rc == CV_OK && w == 400 && h >= 399 && h <= 401, "square page size %dx%d", w, h);
    if (rc == CV_OK) free(bgra);
}

static void test_rotated_cropped(void) {
    uint8_t *bgra = NULL; int w = 0, h = 0; cv_error e;
    cv_code rc = cv_winrt_services()->render_bgra(NULL, DATA "rotcrop.pdf", 0, 300, &bgra, &w, &h, &e);
    CHECK(rc == CV_OK, "render rotcrop: %s", rc ? e.message : "");
    if (rc != CV_OK) return;
    /* MediaBox 600x400, CropBox 400x300, /Rotate 90 -> displayed 300x400 */
    CHECK(w == 300 && h >= 399 && h <= 401, "rotated+cropped size %dx%d (expected 300x400)", w, h);
    if (w == 300) {
        /* the 100x50 block at the CropBox lower-left corner lands at the top-left, 50 wide x 100 tall */
        CHECK(is_dark(px(bgra, w, 10, 10)), "top-left is dark");
        CHECK(is_dark(px(bgra, w, 40, 90)), "block interior is dark");
        CHECK(is_white(px(bgra, w, 100, 10)) && is_white(px(bgra, w, 10, 200)), "outside the block is white");
        CHECK(is_white(px(bgra, w, 280, 380)), "bottom-right is white");
    }
    free(bgra);
}

static void test_data_url_and_png(void) {
    char *url = NULL; int w = 0, h = 0; cv_error e; cv_code rc;
    static const char pfx[] = "data:image/jpeg;base64,";
    rc = cv_winrt_render_data_url(DATA "three_pages.pdf", 0, 300, 85, &url, &w, &h, &e);
    CHECK(rc == CV_OK, "data url: %s", rc ? e.message : "");
    if (rc == CV_OK) {
        uint8_t *buf = (uint8_t *)malloc(strlen(url));
        long n;
        CHECK(!strncmp(url, pfx, strlen(pfx)), "data URL prefix");
        CHECK(w == 300 && h >= 399 && h <= 401, "jpeg size %dx%d", w, h);
        n = buf ? b64decode(url + strlen(pfx), buf) : -1;
        CHECK(n > 100 && buf[0] == 0xFF && buf[1] == 0xD8 && buf[n - 2] == 0xFF && buf[n - 1] == 0xD9, "decodes to a JPEG (%ld bytes)", n);
        free(buf); free(url);
    }
    url = NULL;
    CHECK(cv_winrt_render_data_url(DATA "three_pages.pdf", 0, 300, 0, &url, &w, &h, &e) == CV_E_INVALID_REQUEST, "quality 0 rejected");
    CHECK(cv_winrt_render_data_url(DATA "three_pages.pdf", 0, 8, 85, &url, &w, &h, &e) == CV_E_INVALID_REQUEST, "width 8 rejected");
    CHECK(cv_winrt_render_data_url(DATA "three_pages.pdf", 0, 5000, 85, &url, &w, &h, &e) == CV_E_INVALID_REQUEST, "width 5000 rejected");

    {
        const char *out = "winrt_test_out.png"; FILE *f; uint8_t sig[24]; size_t got = 0;
        remove(out);
        rc = cv_winrt_render_png_file(DATA "three_pages.pdf", 0, 320, out, &e);
        CHECK(rc == CV_OK, "png file: %s", rc ? e.message : "");
        f = fopen(out, "rb");
        if (f) { got = fread(sig, 1, sizeof sig, f); fclose(f); }
        CHECK(got == 24 && !memcmp(sig, "\x89PNG\r\n\x1a\n", 8) && !memcmp(sig + 12, "IHDR", 4), "PNG signature + IHDR");
        if (got == 24) {
            unsigned pw = ((unsigned)sig[16] << 24) | ((unsigned)sig[17] << 16) | ((unsigned)sig[18] << 8) | sig[19];
            unsigned ph = ((unsigned)sig[20] << 24) | ((unsigned)sig[21] << 16) | ((unsigned)sig[22] << 8) | sig[23];
            CHECK(pw == 320 && ph >= 426 && ph <= 428, "PNG size %ux%u", pw, ph);
        }
        remove(out);
    }
}

static void test_errors(void) {
    char *url = NULL; int w, h; cv_error e; cv_code rc; FILE *f; char tmp[MAX_PATH], fake[MAX_PATH], junk[MAX_PATH];
    rc = cv_winrt_render_data_url(DATA "three_pages.pdf", 3, 300, 85, &url, &w, &h, &e);
    CHECK(rc == CV_E_INVALID_REQUEST && !strcmp(e.field, "page"), "page out of range -> invalid_request/page (got %s field '%s')", cv_code_name(rc), e.field);
    rc = cv_winrt_render_data_url(DATA "three_pages.pdf", -1, 300, 85, &url, &w, &h, &e);
    CHECK(rc == CV_E_INVALID_REQUEST && !strcmp(e.field, "page"), "negative page -> invalid_request");
    rc = cv_winrt_render_data_url(DATA "no_such_file.pdf", 0, 300, 85, &url, &w, &h, &e);
    CHECK(rc == CV_E_NOT_FOUND, "missing file -> not_found (got %s)", cv_code_name(rc));
    rc = cv_winrt_render_data_url(DATA "locked.pdf", 0, 300, 85, &url, &w, &h, &e);
    CHECK(rc == CV_E_PDF_PASSWORD_REQUIRED, "locked pdf -> pdf_password_required (got %s: %s, hr 0x%08lX)", cv_code_name(rc), e.message, (unsigned long)e.hresult);

    GetTempPathA(sizeof tmp, tmp);
    _snprintf(fake, sizeof fake - 1, "%swinrt_test_fake.pdf", tmp); fake[sizeof fake - 1] = 0;
    _snprintf(junk, sizeof junk - 1, "%swinrt_test_junk.pdf", tmp); junk[sizeof junk - 1] = 0;
    f = fopen(fake, "wb"); if (f) { fputs("this is just text, not a PDF at all\n", f); fclose(f); }
    rc = cv_winrt_render_data_url(fake, 0, 300, 85, &url, &w, &h, &e);
    CHECK(rc == CV_E_UNSUPPORTED_FORMAT || rc == CV_E_DECODE_FAILED, "non-PDF -> unsupported_format/decode_failed (got %s)", cv_code_name(rc));
    f = fopen(junk, "wb"); if (f) { fputs("%PDF-1.4\n1 0 obj\n<< /Garbage true >>\nendobj\n%%EOF\n", f); fclose(f); }
    rc = cv_winrt_render_data_url(junk, 0, 300, 85, &url, &w, &h, &e);
    CHECK(rc == CV_E_UNSUPPORTED_FORMAT || rc == CV_E_DECODE_FAILED, "broken PDF -> decode_failed (got %s)", cv_code_name(rc));
    remove(fake); remove(junk);
    CHECK(url == NULL, "no URL on failure");
}

static int word_matches(const char *utf8, const wchar_t *want) {
    wchar_t wb[256]; int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wb, 256);
    return n > 0 && !_wcsicmp(wb, want);
}

static void test_ocr(void) {
    const cv_pdf_services *s = cv_winrt_services(); uint8_t *bgra = NULL; int w = 0, h = 0; cv_error e; cv_code rc; cv_ocr_result r;
    size_t i; int hit = 0, inside = 1, lines_ok = 1, prev_line = 0; unsigned long long t0;
    rc = s->render_bgra(s->user, DATA "ocr_pt.pdf", 0, 1700, &bgra, &w, &h, &e);
    CHECK(rc == CV_OK, "render ocr page: %s", rc ? e.message : "");
    if (rc != CV_OK) return;
    t0 = GetTickCount64();
    memset(&r, 0, sizeof r);
    rc = s->ocr(s->user, bgra, w, h, "pt-BR", &r, &e);
    CHECK(rc == CV_OK, "ocr: %s", rc ? e.message : "");
    printf("ocr: %llu ms, %u words:", GetTickCount64() - t0, (unsigned)r.n);
    for (i = 0; i < r.n; i++) {
        printf(" [%s]", r.words[i].text);
        if (word_matches(r.words[i].text, L"Relatório") || word_matches(r.words[i].text, L"inspeção")) hit = 1;
        if (!(r.words[i].x >= 0 && r.words[i].y >= 0 && r.words[i].w > 0 && r.words[i].h > 0 &&
              r.words[i].x + r.words[i].w <= (float)w + 1 && r.words[i].y + r.words[i].h <= (float)h + 1)) inside = 0;
        if (r.words[i].line < prev_line) lines_ok = 0;
        prev_line = r.words[i].line;
    }
    printf("\n");
    CHECK(r.n >= 4, "found words");
    CHECK(hit, "found Relat\\u00f3rio or inspe\\u00e7\\u00e3o with accents");
    CHECK(inside, "word boxes inside the bitmap");
    CHECK(lines_ok, "line indices are non-decreasing");
    cv_ocr_result_free(&r);

    memset(&r, 0, sizeof r);
    rc = s->ocr(s->user, bgra, w, h, "xx-XX", &r, &e);
    CHECK(rc == CV_E_OCR_UNAVAILABLE, "unknown language -> ocr_unavailable (got %s)", cv_code_name(rc));
    CHECK(r.n == 0 && r.words == NULL, "no words on failure");
    rc = s->ocr(s->user, bgra, w, h, "not a tag!!", &r, &e);
    CHECK(rc == CV_E_OCR_UNAVAILABLE, "malformed language -> ocr_unavailable (got %s)", cv_code_name(rc));
    free(bgra);
}

/* ------------------------------------------------------------------- stress */
static volatile LONG g_bad;
static unsigned __stdcall stress_thread(void *p) {
    int idx = (int)(INT_PTR)p, k; (void)idx;
    for (k = 0; k < 6; k++) {
        char *url = NULL; int w, h; cv_error e;
        cv_code rc = cv_winrt_render_data_url(DATA "three_pages.pdf", (idx + k) % 3, 200 + 20 * k, 80, &url, &w, &h, &e);
        if (rc != CV_OK || !url || w != 200 + 20 * k) InterlockedIncrement(&g_bad);
        free(url);
    }
    return 0;
}

static void test_concurrency(void) {
    HANDLE th[10]; int i; ULONGLONG t0 = GetTickCount64();
    for (i = 0; i < 10; i++) th[i] = (HANDLE)_beginthreadex(NULL, 0, stress_thread, (void *)(INT_PTR)i, 0, NULL);
    WaitForMultipleObjects(10, th, TRUE, 60000);
    for (i = 0; i < 10; i++) CloseHandle(th[i]);
    CHECK(g_bad == 0, "%ld concurrent renders failed", (long)g_bad);
    printf("concurrency: 60 renders on 10 threads in %llu ms\n", (unsigned long long)(GetTickCount64() - t0));
}

/* Usage: winrt_tests [caps|bgra|rotcrop|url|errors|ocr|stress ...]  (default: everything) */
static int want(int argc, char **argv, const char *name) {
    int i;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) if (!strcmp(argv[i], name)) return 1;
    return 0;
}

int main(int argc, char **argv) {
    if (want(argc, argv, "caps")) test_caps();
    if (want(argc, argv, "bgra")) test_render_bgra();
    if (want(argc, argv, "rotcrop")) test_rotated_cropped();
    if (want(argc, argv, "url")) test_data_url_and_png();
    if (want(argc, argv, "errors")) test_errors();
    if (want(argc, argv, "ocr")) test_ocr();
    if (want(argc, argv, "stress")) test_concurrency();
    printf("%d checks, %d failed\n", g_checks, g_fail);
    cv_winrt_exit_process(g_fail ? 1 : 0);   /* a plain return can end in a GPU driver fault during exit */
    return g_fail ? 1 : 0;
}
