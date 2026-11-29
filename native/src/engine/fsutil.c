/* File system helpers: UTF-8 <-> UTF-16, long paths, atomic output files, temp dirs. */
#include "engine.h"
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

wchar_t *cv_utf8_to_w(const char *s) {
    int n; wchar_t *w;
    if (!s) return NULL;
    n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

char *cv_w_to_utf8(const wchar_t *s) {
    int n; char *u;
    if (!s) return NULL;
    n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    u = (char *)malloc((size_t)n);
    if (!u) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, s, -1, u, n, NULL, NULL);
    return u;
}

/* Full path in UTF-16 without any \\?\ prefix, forward slashes normalised. */
static wchar_t *full_w(const char *utf8) {
    wchar_t *w = cv_utf8_to_w(utf8), *out; DWORD n, m; size_t i;
    if (!w) return NULL;
    for (i = 0; w[i]; i++) if (w[i] == L'/') w[i] = L'\\';
    if (wcsncmp(w, L"\\\\?\\", 4) == 0) {
        if (wcsncmp(w + 4, L"UNC\\", 4) == 0) { memmove(w + 2, w + 6, (wcslen(w + 6) + 1) * sizeof(wchar_t)); w[0] = L'\\'; w[1] = L'\\'; }
        else memmove(w, w + 4, (wcslen(w + 4) + 1) * sizeof(wchar_t));
    }
    n = GetFullPathNameW(w, 0, NULL, NULL);
    if (!n) { return w; }
    out = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!out) { free(w); return NULL; }
    m = GetFullPathNameW(w, n + 1, out, NULL);
    free(w);
    if (!m || m > n) { free(out); return NULL; }
    /* strip trailing separator (except roots) */
    while (m > 3 && (out[m - 1] == L'\\')) out[--m] = 0;
    return out;
}

wchar_t *cv_wpath(const char *utf8) {
    wchar_t *f = full_w(utf8), *r; size_t n;
    if (!f) return NULL;
    n = wcslen(f);
    if (n >= 240 && wcsncmp(f, L"\\\\?\\", 4) != 0) {
        if (f[0] == L'\\' && f[1] == L'\\') {
            r = (wchar_t *)malloc((n + 8) * sizeof(wchar_t));
            if (!r) { free(f); return NULL; }
            wcscpy(r, L"\\\\?\\UNC\\"); wcscat(r, f + 2);
        } else {
            r = (wchar_t *)malloc((n + 5) * sizeof(wchar_t));
            if (!r) { free(f); return NULL; }
            wcscpy(r, L"\\\\?\\"); wcscat(r, f);
        }
        free(f);
        return r;
    }
    return f;
}

char *cv_norm_path(const char *utf8) {
    wchar_t *f = full_w(utf8); char *r;
    if (!f) return NULL;
    r = cv_w_to_utf8(f);
    free(f);
    return r;
}

int cv_path_equal(const char *a, const char *b) {
    wchar_t *x = full_w(a), *y = full_w(b); int eq = 0;
    if (x && y) eq = CompareStringOrdinal(x, -1, y, -1, TRUE) == CSTR_EQUAL;
    free(x); free(y);
    return eq;
}

const char *cv_basename(const char *p) {
    const char *a = strrchr(p, '\\'), *b = strrchr(p, '/');
    if (b > a) a = b;
    return a ? a + 1 : p;
}

char *cv_dirname(const char *p) {
    const char *b = cv_basename(p); size_t n = (size_t)(b - p); char *r;
    if (n > 1 && (p[n - 1] == '\\' || p[n - 1] == '/') && !(n == 3 && p[1] == ':')) n--;
    r = (char *)malloc(n + 1);
    if (!r) return NULL;
    memcpy(r, p, n); r[n] = 0;
    return r;
}

char *cv_stem(const char *p) {
    const char *b = cv_basename(p), *dot = strrchr(b, '.'); size_t n; char *r;
    n = (dot && dot != b) ? (size_t)(dot - b) : strlen(b);
    r = (char *)malloc(n + 1);
    if (!r) return NULL;
    memcpy(r, b, n); r[n] = 0;
    return r;
}

void cv_ext_lower(const char *p, char *out, size_t cap) {
    const char *b = cv_basename(p), *dot = strrchr(b, '.'); size_t i = 0;
    out[0] = 0;
    if (!dot || dot == b) return;
    for (dot++; *dot && i + 1 < cap; dot++, i++) out[i] = (char)((*dot >= 'A' && *dot <= 'Z') ? *dot + 32 : *dot);
    out[i] = 0;
}

cv_code cv_read_file_w(const wchar_t *wp, const char *disp, size_t maxsize, uint8_t **buf, size_t *n, cv_error *err) {
    HANDLE h; LARGE_INTEGER sz; uint8_t *b; size_t done = 0;
    *buf = NULL; *n = 0;
    h = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), disp, "cannot open file");
    if (!GetFileSizeEx(h, &sz)) { DWORD e = GetLastError(); CloseHandle(h); return cv_fail_win32(err, CV_E_IO_ERROR, e, disp, "cannot stat file"); }
    if ((uint64_t)sz.QuadPart > maxsize || (uint64_t)sz.QuadPart >= (uint64_t)SIZE_MAX / 2) {
        CloseHandle(h);
        cv_fail(err, CV_E_TOO_LARGE, "file exceeds the size limit");
        if (err && disp) strncpy(err->path, disp, sizeof err->path - 1);
        return CV_E_TOO_LARGE;
    }
    b = (uint8_t *)malloc((size_t)sz.QuadPart + 4);
    if (!b) { CloseHandle(h); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
    while (done < (size_t)sz.QuadPart) {
        DWORD got = 0, want = (DWORD)((size_t)sz.QuadPart - done > (1u << 24) ? (1u << 24) : (size_t)sz.QuadPart - done);
        if (!ReadFile(h, b + done, want, &got, NULL) || got == 0) break;
        done += got;
    }
    CloseHandle(h);
    memset(b + done, 0, 4);
    *buf = b; *n = done;
    return CV_OK;
}

cv_code cv_read_file(const char *path, size_t maxsize, uint8_t **buf, size_t *n, cv_error *err) {
    wchar_t *w = cv_wpath(path); cv_code rc;
    if (!w) return cv_fail(err, CV_E_INVALID_REQUEST, "invalid path");
    rc = cv_read_file_w(w, path, maxsize, buf, n, err);
    free(w);
    return rc;
}

cv_code cv_write_file_w(const wchar_t *wp, const void *data, size_t n, cv_error *err) {
    HANDLE h; const uint8_t *p = (const uint8_t *)data;
    h = CreateFileW(wp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), NULL, "cannot create output file");
    while (n) {
        DWORD put = 0, want = (DWORD)(n > (1u << 24) ? (1u << 24) : n);
        if (!WriteFile(h, p, want, &put, NULL) || !put) { DWORD e = GetLastError(); CloseHandle(h); return cv_fail_win32(err, CV_E_IO_ERROR, e, NULL, "write failed"); }
        p += put; n -= put;
    }
    CloseHandle(h);
    return CV_OK;
}

cv_code cv_file_size(const char *path, uint64_t *size, cv_error *err) {
    WIN32_FILE_ATTRIBUTE_DATA a; wchar_t *w = cv_wpath(path);
    if (!w) return cv_fail(err, CV_E_INVALID_REQUEST, "invalid path");
    if (!GetFileAttributesExW(w, GetFileExInfoStandard, &a)) { DWORD e = GetLastError(); free(w); return cv_fail_win32(err, CV_E_IO_ERROR, e, path, "cannot stat file"); }
    free(w);
    *size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    return CV_OK;
}

cv_code cv_ensure_dir(const char *dir, cv_error *err) {
    wchar_t *w = cv_wpath(dir), *p; DWORD a;
    if (!w) return cv_fail(err, CV_E_INVALID_REQUEST, "invalid folder");
    a = GetFileAttributesW(w);
    if (a != INVALID_FILE_ATTRIBUTES) { free(w); return (a & FILE_ATTRIBUTE_DIRECTORY) ? CV_OK : cv_fail(err, CV_E_INVALID_REQUEST, "output folder is a file"); }
    /* create every missing component */
    if (wcslen(w) < 5) { free(w); return cv_fail(err, CV_E_NOT_FOUND, "folder root does not exist"); }
    for (p = w + 4; *p; p++) {
        if (*p == L'\\' && p > w + 3 && p[-1] != L':') {
            *p = 0;
            CreateDirectoryW(w, NULL);
            *p = L'\\';
        }
    }
    if (!CreateDirectoryW(w, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        DWORD e = GetLastError(); free(w);
        return cv_fail_win32(err, CV_E_IO_ERROR, e, dir, "cannot create folder");
    }
    free(w);
    return CV_OK;
}

char *cv_appdata_dir(int local) {
    PWSTR p = NULL; char *r = NULL; wchar_t buf[1100];
    if (SUCCEEDED(SHGetKnownFolderPath(local ? &FOLDERID_LocalAppData : &FOLDERID_RoamingAppData, 0, NULL, &p))) {
        _snwprintf(buf, 1099, L"%ls\\C-onversor", p); buf[1099] = 0;
        r = cv_w_to_utf8(buf);
    }
    if (p) CoTaskMemFree(p);
    return r;
}

static void remove_tree_rec(const wchar_t *dir, int depth) {
    wchar_t pat[1200], sub[1200]; WIN32_FIND_DATAW fd; HANDLE h;
    if (depth > 16) return;
    _snwprintf(pat, 1199, L"%ls\\*", dir); pat[1199] = 0;
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            _snwprintf(sub, 1199, L"%ls\\%ls", dir, fd.cFileName); sub[1199] = 0;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { RemoveDirectoryW(sub); DeleteFileW(sub); }
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { remove_tree_rec(sub, depth + 1); RemoveDirectoryW(sub); }
            else { SetFileAttributesW(sub, FILE_ATTRIBUTE_NORMAL); DeleteFileW(sub); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}
void cv_remove_tree(const wchar_t *wdir) { if (wdir && *wdir) remove_tree_rec(wdir, 0); }

void cv_purge_tmp(void) {
    char *base = cv_appdata_dir(1); char tmp[1100]; wchar_t *w;
    if (!base) return;
    _snprintf(tmp, sizeof tmp - 1, "%s\\tmp", base); tmp[sizeof tmp - 1] = 0;
    w = cv_wpath(tmp);
    if (w) { cv_remove_tree(w); free(w); }
    free(base);
}

static volatile LONG g_tmp_counter;
char *cv_make_tmpdir(cv_error *err) {
    char *base = cv_appdata_dir(1); char p[1200]; char *r = NULL;
    if (!base) { cv_fail(err, CV_E_IO_ERROR, "cannot resolve LOCALAPPDATA"); return NULL; }
    _snprintf(p, sizeof p - 1, "%s\\tmp\\%lu-%lu-%lu", base, (unsigned long)GetCurrentProcessId(),
              (unsigned long)GetTickCount(), (unsigned long)InterlockedIncrement(&g_tmp_counter));
    p[sizeof p - 1] = 0;
    free(base);
    if (cv_ensure_dir(p, err) != CV_OK) return NULL;
    r = _strdup(p);
    return r;
}

void (*cv_reserve_hook)(const char *final_path);

/* ------------------------------------------------------------ output files */
static wchar_t *build_name(const wchar_t *dir, const wchar_t *stem, int n, const wchar_t *ext) {
    size_t cap = wcslen(dir) + wcslen(stem) + wcslen(ext) + 32; wchar_t *r = (wchar_t *)malloc(cap * sizeof(wchar_t));
    if (!r) return NULL;
    if (n == 0) _snwprintf(r, cap - 1, L"%ls\\%ls.%ls", dir, stem, ext);
    else _snwprintf(r, cap - 1, L"%ls\\%ls (%d).%ls", dir, stem, n, ext);
    r[cap - 1] = 0;
    return r;
}

cv_code cv_outfile_begin(cv_outfile *of, const char *dir, const char *stem, const char *ext, int conflict,
                         const char *const *inputs, int n_inputs, int *skip, cv_error *err) {
    wchar_t *wdir = NULL, *wstem = cv_utf8_to_w(stem), *wext = cv_utf8_to_w(ext), *cand = NULL;
    char *dir_n = cv_norm_path(dir);
    int n, i, force_rename = 0; cv_code rc = CV_OK;
    memset(of, 0, sizeof *of);
    *skip = 0;
    if (!wstem || !wext || !dir_n) { rc = cv_fail(err, CV_E_INVALID_REQUEST, "invalid output name"); goto done; }
    if ((rc = cv_ensure_dir(dir_n, err)) != CV_OK) goto done;
    wdir = cv_utf8_to_w(dir_n);
    for (n = 0; n < 100000; n++) {
        HANDLE h; char *cu; int is_input = 0;
        cand = build_name(wdir, wstem, n, wext);
        if (!cand) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto done; }
        cu = cv_w_to_utf8(cand);
        for (i = 0; i < n_inputs; i++) if (cu && cv_path_equal(cu, inputs[i])) is_input = 1;
        free(cu);
        if (is_input) force_rename = 1;
        if (is_input) { free(cand); cand = NULL; continue; }
        {
            wchar_t *lp; char *cu2 = cv_w_to_utf8(cand);
            lp = cv_wpath(cu2); free(cu2);
            if (!lp) { rc = cv_fail(err, CV_E_INVALID_REQUEST, "invalid output path"); goto done; }
            if (conflict == 1 && !force_rename) {
                /* overwrite: take the existing name; replaced at commit */
                h = CreateFileW(lp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
                of->placeholder = 0;
                of->final_w = lp;
                if (cv_reserve_hook) { const wchar_t *sh = lp; char *u8; if (!wcsncmp(sh, L"\\\\?\\", 4)) sh += 4; u8 = cv_w_to_utf8(sh); if (u8) { cv_reserve_hook(u8); free(u8); } }
                break;
            }
            h = CreateFileW(lp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                CloseHandle(h); of->placeholder = 1; of->final_w = lp;
                if (cv_reserve_hook) { const wchar_t *sh = lp; char *u8; if (!wcsncmp(sh, L"\\\\?\\", 4)) sh += 4; u8 = cv_w_to_utf8(sh); if (u8) { cv_reserve_hook(u8); free(u8); } }
                break;
            }
            if (GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_ACCESS_DENIED) {
                DWORD a = GetFileAttributesW(lp);
                if (a != INVALID_FILE_ATTRIBUTES) {
                    free(lp);
                    if (conflict == 2 && !force_rename) { *skip = 1; goto done; }
                    free(cand); cand = NULL;
                    continue;
                }
            }
            { DWORD e = GetLastError(); free(lp); rc = cv_fail_win32(err, CV_E_IO_ERROR, e, dir_n, "cannot create output file"); goto done; }
        }
    }
    if (!of->final_w) { rc = cv_fail(err, CV_E_IO_ERROR, "no free output name"); goto done; }
    {
        size_t tl = wcslen(of->final_w) + 16;
        of->tmp_w = (wchar_t *)malloc(tl * sizeof(wchar_t));
        if (!of->tmp_w) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto done; }
        _snwprintf(of->tmp_w, tl - 1, L"%ls.c-onv.tmp", of->final_w); of->tmp_w[tl - 1] = 0;
        {
            const wchar_t *shown = of->final_w; if (wcsncmp(shown, L"\\\\?\\", 4) == 0) shown += 4;
            of->final_utf8 = cv_w_to_utf8(shown);
        }
    }
done:
    free(wdir); free(wstem); free(wext); free(cand); free(dir_n);
    if (rc != CV_OK) cv_outfile_free(of);
    return rc;
}

cv_code cv_outfile_commit(cv_outfile *of, cv_error *err) {
    if (!MoveFileExW(of->tmp_w, of->final_w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        return cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), of->final_utf8, "cannot move output into place");
    }
    of->committed = 1;
    return CV_OK;
}

void cv_outfile_abort(cv_outfile *of) {
    if (of->tmp_w) DeleteFileW(of->tmp_w);
    if (of->placeholder && !of->committed && of->final_w) DeleteFileW(of->final_w);
}

void cv_outfile_free(cv_outfile *of) {
    free(of->final_w); free(of->tmp_w); free(of->final_utf8);
    memset(of, 0, sizeof *of);
}
