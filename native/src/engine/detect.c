/* Format detection (magic bytes first, extension second) and folder expansion. */
#include "engine.h"
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M_IMG (CV_TBIT(CV_T_PNG) | CV_TBIT(CV_T_JPG) | CV_TBIT(CV_T_WEBP) | CV_TBIT(CV_T_BMP) | CV_TBIT(CV_T_GIF) | CV_TBIT(CV_T_TIFF) | CV_TBIT(CV_T_ICO) | CV_TBIT(CV_T_PDF))

static int g_heic = -1, g_avif = -1;

void cv_probe_decoders(int *heic, int *avif) {
    if (g_heic < 0) {
        IWICImagingFactory *f = NULL; IEnumUnknown *en = NULL; int h = 0, a = 0;
        HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED); int uninit = SUCCEEDED(hr);
        if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f))) {
            if (SUCCEEDED(IWICImagingFactory_CreateComponentEnumerator(f, WICDecoder, WICComponentEnumerateDefault, &en))) {
                IUnknown *u = NULL; ULONG got = 0;
                while (IEnumUnknown_Next(en, 1, &u, &got) == S_OK && got == 1) {
                    IWICBitmapDecoderInfo *di = NULL;
                    if (SUCCEEDED(IUnknown_QueryInterface(u, &IID_IWICBitmapDecoderInfo, (void **)&di))) {
                        WCHAR ext[512]; UINT n = 0;
                        if (SUCCEEDED(IWICBitmapDecoderInfo_GetFileExtensions(di, 511, ext, &n))) {
                            ext[511] = 0;
                            _wcslwr(ext);
                            if (wcsstr(ext, L".heic")) h = 1;
                            if (wcsstr(ext, L".avif")) a = 1;
                        }
                        IWICBitmapDecoderInfo_Release(di);
                    }
                    IUnknown_Release(u);
                }
                IEnumUnknown_Release(en);
            }
            IWICImagingFactory_Release(f);
        }
        if (uninit) CoUninitialize();
        g_avif = a; g_heic = h;
    }
    if (heic) *heic = g_heic;
    if (avif) *avif = g_avif;
}

static int ext_in(const char *ext, const char *list) {
    /* list: space separated */
    size_t n = strlen(ext); const char *p = list;
    if (!n) return 0;
    while (*p) {
        const char *e = strchr(p, ' ');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == n && !memcmp(p, ext, n)) return 1;
        if (!e) break;
        p = e + 1;
    }
    return 0;
}

static const char *lit_ext(const char *e) {
    static const char *k[] = {"docx", "xlsx", "pptx", "odt", "ods", "odp", "doc", "xls", "ppt"};
    size_t i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++) if (!strcmp(e, k[i])) return k[i];
    return NULL;
}

int cv_detect_buffer(const uint8_t *h, size_t n, const char *ext, const char **format, const char **kind, unsigned *targets) {
    *format = NULL; *kind = "unknown"; *targets = 0;
    if (n >= 8 && !memcmp(h, "\x89PNG\r\n\x1a\n", 8)) *format = "png";
    else if (n >= 3 && h[0] == 0xFF && h[1] == 0xD8 && h[2] == 0xFF) *format = "jpg";
    else if (n >= 6 && (!memcmp(h, "GIF87a", 6) || !memcmp(h, "GIF89a", 6))) *format = "gif";
    else if (n >= 2 && h[0] == 'B' && h[1] == 'M' && n >= 14) *format = "bmp";
    else if (n >= 4 && (!memcmp(h, "II*\0", 4) || !memcmp(h, "MM\0*", 4))) *format = "tiff";
    else if (n >= 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WEBP", 4)) *format = "webp";
    else if (n >= 6 && !memcmp(h, "\0\0\1\0", 4)) *format = "ico";
    else if (n >= 12 && !memcmp(h + 4, "ftyp", 4)) {
        const uint8_t *b = h + 8;
        if (!memcmp(b, "heic", 4) || !memcmp(b, "heix", 4) || !memcmp(b, "hevc", 4) || !memcmp(b, "mif1", 4)) *format = "heic";
        else if (!memcmp(b, "avif", 4) || !memcmp(b, "avis", 4)) *format = "avif";
    }
    if (!*format && n >= 4 && !memcmp(h, "PK\3\4", 4)) {
        if (!strcmp(ext, "docx") || !strcmp(ext, "xlsx") || !strcmp(ext, "pptx") || !strcmp(ext, "odt") || !strcmp(ext, "ods") || !strcmp(ext, "odp"))
            *format = lit_ext(ext);
    }
    if (!*format && n >= 4 && !memcmp(h, "\xD0\xCF\x11\xE0", 4)) {
        if (!strcmp(ext, "doc") || !strcmp(ext, "xls") || !strcmp(ext, "ppt")) *format = lit_ext(ext);
    }
    if (!*format && n >= 5 && !memcmp(h, "{\\rtf", 5)) *format = "rtf";
    if (!*format && n >= 5) {
        /* PDF: "%PDF-" anywhere in the first 1024 bytes (docs/pdf-tools.md section 3) */
        size_t lim = n < 1024 ? n : 1024, i;
        for (i = 0; i + 5 <= lim; i++) if (h[i] == '%' && !memcmp(h + i, "%PDF-", 5)) { *format = "pdf"; break; }
    }

    if (*format) {
        const char *f = *format;
        if (!strcmp(f, "png") || !strcmp(f, "jpg") || !strcmp(f, "gif") || !strcmp(f, "bmp") || !strcmp(f, "tiff") ||
            !strcmp(f, "webp") || !strcmp(f, "ico") || !strcmp(f, "heic") || !strcmp(f, "avif")) {
            *kind = "image"; *targets = M_IMG;
        } else if (!strcmp(f, "pdf")) { *kind = "pdf"; *targets = 0; }
        else if (!strcmp(f, "xlsx")) { *kind = "spreadsheet"; *targets = CV_TBIT(CV_T_PDF) | CV_TBIT(CV_T_CSV) | CV_TBIT(CV_T_JSON); }
        else { *kind = "document"; *targets = CV_TBIT(CV_T_PDF); }
        return 1;
    }
    /* text formats by extension; reject binary content */
    {
        size_t i; int nul = 0, bom16 = (n >= 2 && ((h[0] == 0xFF && h[1] == 0xFE) || (h[0] == 0xFE && h[1] == 0xFF)));
        for (i = 0; i < n; i++) if (h[i] == 0) nul = 1;
        if (nul && !bom16) return 0;
        if (ext_in(ext, "csv")) { *format = "csv"; *kind = "data"; *targets = CV_TBIT(CV_T_JSON) | CV_TBIT(CV_T_XLSX) | CV_TBIT(CV_T_TEXT); }
        else if (ext_in(ext, "tsv")) { *format = "tsv"; *kind = "data"; *targets = CV_TBIT(CV_T_JSON) | CV_TBIT(CV_T_XLSX) | CV_TBIT(CV_T_TEXT); }
        else if (ext_in(ext, "json")) { *format = "json"; *kind = "data"; *targets = CV_TBIT(CV_T_CSV) | CV_TBIT(CV_T_XLSX) | CV_TBIT(CV_T_YAML) | CV_TBIT(CV_T_TEXT); }
        else if (ext_in(ext, "yaml yml")) { *format = "yaml"; *kind = "data"; *targets = CV_TBIT(CV_T_JSON) | CV_TBIT(CV_T_TEXT); }
        else if (ext_in(ext, "txt md log ini xml html htm srt")) { *format = "txt"; *kind = "text"; *targets = CV_TBIT(CV_T_TEXT); }
        else return 0;
        return 1;
    }
}

void cv_fileinfo_free(cv_fileinfo *f) { free(f->path); free(f->name); memset(f, 0, sizeof *f); }

cv_code cv_inspect_one(const char *path, cv_fileinfo *out, cv_error *err) {
    wchar_t *w = cv_wpath(path); HANDLE h; LARGE_INTEGER sz; uint8_t head[1024]; DWORD got = 0;
    const char *fmt, *kind; unsigned targets; char ext[16];
    memset(out, 0, sizeof *out);
    if (!w) return cv_fail(err, CV_E_INVALID_REQUEST, "invalid path");
    h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), path, "cannot open file");
    if (!GetFileSizeEx(h, &sz)) sz.QuadPart = 0;
    ReadFile(h, head, sizeof head, &got, NULL);
    CloseHandle(h);
    cv_ext_lower(path, ext, sizeof ext);
    out->path = cv_norm_path(path);
    out->name = _strdup(cv_basename(out->path ? out->path : path));
    strncpy(out->ext, ext, sizeof out->ext - 1);
    out->size = (uint64_t)sz.QuadPart;
    if (!out->path || !out->name) { cv_fileinfo_free(out); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
    out->kind = "unknown";
    if (!cv_detect_buffer(head, got, ext, &fmt, &kind, &targets)) {
        return cv_fail(err, CV_E_UNSUPPORTED_FORMAT, "unrecognised file format");
    }
    if (!strcmp(fmt, "heic") || !strcmp(fmt, "avif")) {
        int hh, aa; cv_probe_decoders(&hh, &aa);
        if (!((fmt[0] == 'h') ? hh : aa)) return cv_fail(err, CV_E_UNSUPPORTED_FORMAT, "no Windows codec for this image format");
    }
    out->format = fmt; out->kind = kind; out->targets = targets;
    return CV_OK;
}

static void add_skip(cv_inspect_result *r, const char *path, cv_code c) {
    if (r->nskipped == r->capskipped) {
        size_t nc = r->capskipped ? r->capskipped * 2 : 16;
        cv_skipped *p = (cv_skipped *)realloc(r->skipped, nc * sizeof *p);
        if (!p) return;
        r->skipped = p; r->capskipped = nc;
    }
    r->skipped[r->nskipped].path = _strdup(path);
    r->skipped[r->nskipped].reason = c;
    r->nskipped++;
}

static void add_file(cv_inspect_result *r, cv_fileinfo *fi) {
    if (r->nfiles == r->capfiles) {
        size_t nc = r->capfiles ? r->capfiles * 2 : 16;
        cv_fileinfo *p = (cv_fileinfo *)realloc(r->files, nc * sizeof *p);
        if (!p) { cv_fileinfo_free(fi); return; }
        r->files = p; r->capfiles = nc;
    }
    r->files[r->nfiles++] = *fi;
}

static void one_path(cv_inspect_result *r, const char *path, int pdf_only) {
    cv_fileinfo fi; cv_error e;
    cv_error_clear(&e);
    if (cv_inspect_one(path, &fi, &e) == CV_OK) {
        int is_pdf = fi.format && !strcmp(fi.format, "pdf");
        /* purpose "convert": a PDF has no targets and is skipped; purpose "pdf": only PDFs are accepted */
        if (is_pdf != (pdf_only != 0)) { add_skip(r, fi.path, CV_E_UNSUPPORTED_FORMAT); cv_fileinfo_free(&fi); }
        else add_file(r, &fi);
    }
    else { char *n = cv_norm_path(path); add_skip(r, n ? n : path, e.code); free(n); }
}

static void walk(cv_inspect_result *r, const char *dir, int recursive, int pdf_only, int depth, volatile LONG *cancel, int *limit_hit) {
    char *pat = NULL; wchar_t *wpat, *wdir; WIN32_FIND_DATAW fd; HANDLE h; size_t dl = strlen(dir);
    if (depth > CV_MAX_DEPTH || (cancel && *cancel)) return;
    pat = (char *)malloc(dl + 3);
    if (!pat) return;
    memcpy(pat, dir, dl); memcpy(pat + dl, "\\*", 3);
    wdir = cv_wpath(pat);
    free(pat);
    if (!wdir) return;
    wpat = wdir;
    h = FindFirstFileExW(wpat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    free(wdir);
    if (h == INVALID_HANDLE_VALUE) { add_skip(r, dir, cv_code_from_win32(GetLastError())); return; }
    do {
        char *name, *full; size_t fl;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        name = cv_w_to_utf8(fd.cFileName);
        if (!name) continue;
        fl = dl + strlen(name) + 2;
        full = (char *)malloc(fl);
        if (!full) { free(name); continue; }
        _snprintf(full, fl, "%s\\%s", dir, name); full[fl - 1] = 0;
        free(name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (recursive) walk(r, full, recursive, pdf_only, depth + 1, cancel, limit_hit);
        } else {
            if (r->nfiles + r->nskipped >= CV_MAX_FILES) {
                if (!*limit_hit) { add_skip(r, full, CV_E_LIMIT_EXCEEDED); *limit_hit = 1; }
            } else one_path(r, full, pdf_only);
        }
        free(full);
        if (cancel && *cancel) break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void cv_inspect_result_free(cv_inspect_result *r) {
    size_t i;
    for (i = 0; i < r->nfiles; i++) cv_fileinfo_free(&r->files[i]);
    for (i = 0; i < r->nskipped; i++) free(r->skipped[i].path);
    free(r->files); free(r->skipped);
    memset(r, 0, sizeof *r);
}

void cv_inspect_paths_purpose(const char *const *paths, size_t n, int recursive, int pdf_only, volatile LONG *cancel,
                              cv_inspect_result *out) {
    size_t i; int limit_hit = 0;
    memset(out, 0, sizeof *out);
    for (i = 0; i < n; i++) {
        char *np = cv_norm_path(paths[i]); wchar_t *w; DWORD a;
        if (!np) { add_skip(out, paths[i], CV_E_INVALID_REQUEST); continue; }
        w = cv_wpath(np);
        a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
        free(w);
        if (a == INVALID_FILE_ATTRIBUTES) add_skip(out, np, cv_code_from_win32(GetLastError()) == CV_E_IO_ERROR ? CV_E_NOT_FOUND : cv_code_from_win32(GetLastError()));
        else if (a & FILE_ATTRIBUTE_DIRECTORY) walk(out, np, recursive, pdf_only, 0, cancel, &limit_hit);
        else if (out->nfiles + out->nskipped >= CV_MAX_FILES) { if (!limit_hit) { add_skip(out, np, CV_E_LIMIT_EXCEEDED); limit_hit = 1; } }
        else one_path(out, np, pdf_only);
        free(np);
        if (cancel && *cancel) break;
    }
}

void cv_inspect_paths(const char *const *paths, size_t n, int recursive, volatile LONG *cancel, cv_inspect_result *out) {
    cv_inspect_paths_purpose(paths, n, recursive, 0, cancel, out);
}
