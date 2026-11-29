/* Office -> PDF through a headless LibreOffice child process (Job Object, timeout, serialised). */
#include "engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static HANDLE g_slot;

static BOOL CALLBACK init_slot(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; g_slot = CreateMutexW(NULL, FALSE, NULL); return TRUE; }

static int file_exists_w(const wchar_t *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }

/* Resolve soffice.com from a configured file or folder, or auto-detect. Result is a UTF-16 full path. */
static int find_soffice(const char *configured, wchar_t *out, size_t cap) {
    wchar_t dir[1024]; HKEY k; DWORD sz;
    out[0] = 0;
    if (configured && *configured) {
        wchar_t *w = cv_utf8_to_w(configured);
        if (w) {
            DWORD a = GetFileAttributesW(w);
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) {
                wcsncpy(out, w, cap - 1); out[cap - 1] = 0; free(w);
                /* prefer soffice.com next to a given soffice.exe */
                { size_t l = wcslen(out); if (l > 4 && !_wcsicmp(out + l - 4, L".exe")) { wchar_t t[1100]; wcscpy(t, out); wcscpy(t + l - 4, L".com"); if (file_exists_w(t)) wcscpy(out, t); } }
                return 1;
            }
            _snwprintf(dir, 1023, L"%ls", w); dir[1023] = 0; free(w);
            { wchar_t t[1100]; _snwprintf(t, 1099, L"%ls\\soffice.com", dir); t[1099] = 0; if (file_exists_w(t)) { wcsncpy(out, t, cap - 1); out[cap - 1] = 0; return 1; }
              _snwprintf(t, 1099, L"%ls\\program\\soffice.com", dir); t[1099] = 0; if (file_exists_w(t)) { wcsncpy(out, t, cap - 1); out[cap - 1] = 0; return 1; } }
        }
        return 0;
    }
    {
        static const REGSAM views[] = {KEY_WOW64_64KEY, KEY_WOW64_32KEY}; int i;
        for (i = 0; i < 2; i++) {
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\LibreOffice\\UNO\\InstallPath", 0, KEY_READ | views[i], &k) == ERROR_SUCCESS) {
                sz = sizeof dir - 2;
                if (RegQueryValueExW(k, NULL, NULL, NULL, (LPBYTE)dir, &sz) == ERROR_SUCCESS) {
                    wchar_t t[1100]; dir[sizeof dir / sizeof dir[0] - 1] = 0;
                    _snwprintf(t, 1099, L"%ls\\soffice.com", dir); t[1099] = 0;
                    if (file_exists_w(t)) { wcsncpy(out, t, cap - 1); out[cap - 1] = 0; RegCloseKey(k); return 1; }
                }
                RegCloseKey(k);
            }
        }
    }
    {
        const wchar_t *def = L"C:\\Program Files\\LibreOffice\\program\\soffice.com";
        if (file_exists_w(def)) { wcsncpy(out, def, cap - 1); out[cap - 1] = 0; return 1; }
    }
    return 0;
}

void cv_lo_probe(const char *configured, cv_lo_info *info) {
    wchar_t p[1100]; memset(info, 0, sizeof *info);
    if (!find_soffice(configured, p, 1100)) return;
    {
        char *u = cv_w_to_utf8(p);
        if (u) { strncpy(info->path, u, sizeof info->path - 1); free(u); }
    }
    info->available = 1;
    {
        wchar_t exe[1100]; DWORD h = 0, sz; size_t l = wcslen(p);
        wcscpy(exe, p);
        if (l > 4) wcscpy(exe + l - 4, L".exe");
        sz = GetFileVersionInfoSizeW(exe, &h);
        if (sz) {
            void *d = malloc(sz); VS_FIXEDFILEINFO *fi = NULL; UINT fl = 0;
            if (d && GetFileVersionInfoW(exe, 0, sz, d) && VerQueryValueW(d, L"\\", (LPVOID *)&fi, &fl) && fi)
                _snprintf(info->version, sizeof info->version - 1, "%u.%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS), LOWORD(fi->dwFileVersionLS));
            free(d);
        }
    }
}

/* percent-encode a UTF-8 path for a file:/// URL */
static void url_encode(const char *s, char *out, size_t cap) {
    size_t o = 0;
    for (; *s && o + 4 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\\') out[o++] = '/';
        else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || strchr("-_.~/:", c)) out[o++] = (char)c;
        else { _snprintf(out + o, 4, "%%%02X", c); o += 3; }
    }
    out[o] = 0;
}

static void read_tail(const wchar_t *logpath, char *dst, size_t cap) {
    HANDLE h = CreateFileW(logpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz; DWORD got = 0; size_t want;
    dst[0] = 0;
    if (h == INVALID_HANDLE_VALUE) return;
    if (GetFileSizeEx(h, &sz)) {
        LARGE_INTEGER pos; want = (size_t)(sz.QuadPart < (LONGLONG)cap - 1 ? sz.QuadPart : (LONGLONG)cap - 1);
        pos.QuadPart = sz.QuadPart - (LONGLONG)want;
        SetFilePointerEx(h, pos, NULL, FILE_BEGIN);
        if (ReadFile(h, dst, (DWORD)want, &got, NULL)) dst[got] = 0;
        /* keep the log valid UTF-8 / printable */
        { DWORD i; for (i = 0; i < got; i++) if ((unsigned char)dst[i] < 0x20 && dst[i] != '\n' && dst[i] != '\r' && dst[i] != '\t') dst[i] = ' '; }
    }
    CloseHandle(h);
}

cv_code cv_office_to_pdf(const char *input, const char *lo_path, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err) {
    wchar_t soffice[1100]; wchar_t *winput = NULL, *wtmp = NULL, *wcmd = NULL, logp[1200], outp[1300];
    char *tmpdir = NULL, *appdir = NULL, *stem = NULL; char profile_url[1500], prof[1100];
    HANDLE job = NULL, logh = INVALID_HANDLE_VALUE, nulh = INVALID_HANDLE_VALUE; PROCESS_INFORMATION pi; STARTUPINFOW si; cv_code rc = CV_OK;
    DWORD start, exitcode = 0; int slot = 0;
    SECURITY_ATTRIBUTES sa; JOBOBJECT_EXTENDED_LIMIT_INFORMATION jl; size_t cmdcap;
    memset(&pi, 0, sizeof pi);
    InitOnceExecuteOnce(&g_once, init_slot, NULL, NULL);
    if (!find_soffice(lo_path, soffice, 1100)) return cv_fail(err, CV_E_LIBREOFFICE_MISSING, "LibreOffice was not found");

    /* serialise LibreOffice jobs */
    for (;;) {
        DWORD w = WaitForSingleObject(g_slot, 200);
        if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED) { slot = 1; break; }
        if (cv_cancelled(ctx)) return cv_fail(err, CV_E_CANCELLED, "cancelled");
    }
    cv_progress(ctx, -1, "libreoffice");
    tmpdir = cv_make_tmpdir(err);
    appdir = cv_appdata_dir(1);
    if (!tmpdir || !appdir) { rc = err && err->code ? err->code : cv_fail(err, CV_E_IO_ERROR, "cannot prepare temp folder"); goto done; }
    _snprintf(prof, sizeof prof - 1, "%s\\lo-profile", appdir); prof[sizeof prof - 1] = 0;
    { char enc[1400]; url_encode(prof, enc, sizeof enc); _snprintf(profile_url, sizeof profile_url - 1, "file:///%s", enc); profile_url[sizeof profile_url - 1] = 0; }
    winput = cv_wpath(input);
    wtmp = cv_utf8_to_w(tmpdir);
    stem = cv_stem(input);
    if (!winput || !wtmp || !stem) { rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto done; }
    {
        wchar_t *wprof = cv_utf8_to_w(profile_url);
        wchar_t *inshown = winput; if (!wcsncmp(inshown, L"\\\\?\\", 4)) inshown += 4;
        cmdcap = wcslen(soffice) + wcslen(wprof) + wcslen(wtmp) + wcslen(inshown) + 400;
        wcmd = (wchar_t *)malloc(cmdcap * sizeof(wchar_t));
        if (!wcmd || !wprof) { free(wprof); rc = cv_fail(err, CV_E_INTERNAL, "out of memory"); goto done; }
        _snwprintf(wcmd, cmdcap - 1, L"\"%ls\" --headless --norestore --nologo --nodefault --nolockcheck \"-env:UserInstallation=%ls\" --convert-to pdf --outdir \"%ls\" \"%ls\"",
                   soffice, wprof, wtmp, inshown);
        wcmd[cmdcap - 1] = 0;
        free(wprof);
    }
    _snwprintf(logp, 1199, L"%ls\\lo.log", wtmp); logp[1199] = 0;
    memset(&sa, 0, sizeof sa); sa.nLength = sizeof sa; sa.bInheritHandle = TRUE;
    logh = CreateFileW(logp, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    nulh = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    memset(&si, 0, sizeof si); si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nulh; si.hStdOutput = logh; si.hStdError = logh;
    job = CreateJobObjectW(NULL, NULL);
    if (job) {
        memset(&jl, 0, sizeof jl);
        jl.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jl, sizeof jl);
    }
    if (!CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, NULL, wtmp, &si, &pi)) {
        rc = cv_fail_win32(err, CV_E_LIBREOFFICE_FAILED, GetLastError(), NULL, "cannot start LibreOffice");
        goto done;
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    start = GetTickCount();
    for (;;) {
        DWORD w = WaitForSingleObject(pi.hProcess, 200);
        if (w == WAIT_OBJECT_0) break;
        if (cv_cancelled(ctx)) { if (job) TerminateJobObject(job, 1); else TerminateProcess(pi.hProcess, 1); rc = cv_fail(err, CV_E_CANCELLED, "cancelled"); goto done; }
        if (GetTickCount() - start > CV_LO_TIMEOUT_MS) {
            if (job) TerminateJobObject(job, 1); else TerminateProcess(pi.hProcess, 1);
            rc = cv_fail(err, CV_E_TIMEOUT, "LibreOffice did not finish within %u s", CV_LO_TIMEOUT_MS / 1000);
            goto done;
        }
    }
    GetExitCodeProcess(pi.hProcess, &exitcode);
    {
        wchar_t *wstem = cv_utf8_to_w(stem);
        _snwprintf(outp, 1299, L"%ls\\%ls.pdf", wtmp, wstem ? wstem : L"out"); outp[1299] = 0;
        free(wstem);
    }
    if (!file_exists_w(outp)) {
        cv_fail(err, CV_E_LIBREOFFICE_FAILED, "LibreOffice did not produce a PDF (exit code %lu)", (unsigned long)exitcode);
        err->exit_code = (int)exitcode;
        if (logh != INVALID_HANDLE_VALUE) { CloseHandle(logh); logh = INVALID_HANDLE_VALUE; }
        read_tail(logp, err->log, 2048);
        rc = CV_E_LIBREOFFICE_FAILED;
        goto done;
    }
    if (!MoveFileExW(outp, tmp_w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) { rc = cv_fail_win32(err, CV_E_IO_ERROR, GetLastError(), NULL, "cannot store converted PDF"); goto done; }
done:
    if (job) { TerminateJobObject(job, 1); } /* make sure no soffice process outlives the job */
    if (pi.hProcess) WaitForSingleObject(pi.hProcess, 3000);
    if (pi.hThread) CloseHandle(pi.hThread);
    if (pi.hProcess) CloseHandle(pi.hProcess);
    if (job) CloseHandle(job); /* KILL_ON_JOB_CLOSE reaps any leftover soffice.bin */
    if (logh != INVALID_HANDLE_VALUE) CloseHandle(logh);
    if (nulh != INVALID_HANDLE_VALUE) CloseHandle(nulh);
    if (wtmp) { int tries; for (tries = 0; tries < 10; tries++) { cv_remove_tree(wtmp); if (GetFileAttributesW(wtmp) == INVALID_FILE_ATTRIBUTES) break; Sleep(100); } }
    if (slot) ReleaseMutex(g_slot);
    free(winput); free(wtmp); free(wcmd); free(tmpdir); free(appdir); free(stem);
    return rc;
}
