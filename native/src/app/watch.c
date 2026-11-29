/* Watched folders: ReadDirectoryChangesW, stability check, output-folder exclusion. */
#include "app.h"
#include <stdio.h>
#include <wctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *path;
    ULONGLONG first_seen, stable_since;
    uint64_t size;
    FILETIME mtime;
    int accepted;
} cand_t;

typedef struct {
    const watch_rule *rule;
    HANDLE thread, stop;
    volatile LONG active;
    int processed, failed;
    char last[32];
    cv_error err; int has_err;
} rt_t;

static SRWLOCK g_ctl = SRWLOCK_INIT;   /* serialises stop/restart */
static CRITICAL_SECTION g_cs;
static int g_init;
static settings_t g_cfg;
static rt_t *g_rt; static int g_nrt;

static void ensure_init(void) { if (!g_init) { InitializeCriticalSection(&g_cs); g_init = 1; } }

static void now_iso(char *out) {
    SYSTEMTIME st; GetSystemTime(&st);
    _snprintf(out, 31, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    out[31] = 0;
}

static void touch(rt_t *r) { EnterCriticalSection(&g_cs); now_iso(r->last); LeaveCriticalSection(&g_cs); }

static void emit_event(const char *rule_id, const char *kind, const char *path, const char *output, const cv_error *err) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, o, "ruleId", rule_id);
    yyjson_mut_obj_add_str(d, o, "kind", kind);
    if (path) yyjson_mut_obj_add_strcpy(d, o, "path", path);
    if (output) yyjson_mut_obj_add_strcpy(d, o, "output", output);
    if (err) yyjson_mut_obj_add_val(d, o, "error", cv_error_json(d, err));
    events_emit_doc("watch.event", d, o);
    yyjson_mut_doc_free(d);
}

/* case-insensitive glob with * and ? */
static int glob_match(const wchar_t *p, const wchar_t *s) {
    const wchar_t *star = NULL, *ss = s;
    while (*s) {
        if (*p == L'?' || towlower(*p) == towlower(*s)) { p++; s++; }
        else if (*p == L'*') { star = p++; ss = s; }
        else if (star) { p = star + 1; s = ++ss; }
        else return 0;
    }
    while (*p == L'*') p++;
    return *p == 0;
}

static int name_matches(const watch_rule *r, const char *path) {
    int i; wchar_t *wn; const char *base = cv_basename(path); int ok = 0;
    if (r->ninclude == 0) return 1;
    wn = cv_utf8_to_w(base);
    if (!wn) return 0;
    for (i = 0; i < r->ninclude && !ok; i++) {
        wchar_t *wp = cv_utf8_to_w(r->include[i]);
        if (wp && glob_match(wp, wn)) ok = 1;
        free(wp);
    }
    free(wn);
    return ok;
}

static int inside(const char *dir, const char *path) {
    size_t l = strlen(dir);
    if (!dir[0]) return 0;
    return _strnicmp(dir, path, l) == 0 && (path[l] == '\\' || path[l] == 0);
}

static int is_tmp(const char *path) { size_t l = strlen(path); return l > 10 && !_stricmp(path + l - 10, ".c-onv.tmp"); }

static void submit(rt_t *rt, const char *path) {
    const watch_rule *r = rt->rule; job_request req; char batch[16]; char ids[1][16]; cv_options o = g_cfg.defaults; cv_error e;
    memset(&req, 0, sizeof req);
    if (r->options_json) {
        yyjson_doc *d = yyjson_read(r->options_json, strlen(r->options_json), 0);
        if (d) { cv_options_apply_json(&o, yyjson_doc_get_root(d), &e); yyjson_doc_free(d); }
    }
    req.inputs = (char **)calloc(1, sizeof(char *)); req.inputs[0] = _strdup(path); req.n_inputs = 1; req.target = r->target; req.opts = o;
    jobs_submit(&req, 1, &r->output, g_cfg.lo_path, r->id, batch, ids);
    jobs_free_request(&req);
}

static DWORD WINAPI watch_thread(LPVOID p) {
    rt_t *rt = (rt_t *)p; const watch_rule *r = rt->rule;
    char *folder = cv_norm_path(r->folder), *outdir = r->output.mode == 1 ? cv_norm_path(r->output.folder) : NULL;
    wchar_t *wfolder = cv_wpath(r->folder);
    HANDLE dir, ev = CreateEventW(NULL, TRUE, FALSE, NULL); OVERLAPPED ov; uint8_t *buf = (uint8_t *)malloc(65536);
    cand_t *cands = NULL; size_t ncand = 0, capcand = 0, i; int pending = 0;
    cv_wic_init_thread();
    dir = wfolder ? CreateFileW(wfolder, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL) : INVALID_HANDLE_VALUE;
    if (dir == INVALID_HANDLE_VALUE) {
        EnterCriticalSection(&g_cs);
        cv_fail_win32(&rt->err, CV_E_IO_ERROR, GetLastError(), r->folder, "cannot watch folder");
        rt->has_err = 1;
        LeaveCriticalSection(&g_cs);
        emit_event(r->id, "error", r->folder, NULL, &rt->err);
        goto done;
    }
    InterlockedExchange(&rt->active, 1);
    touch(rt);
    emit_event(r->id, "started", folder, NULL, NULL);
    memset(&ov, 0, sizeof ov); ov.hEvent = ev;
    for (;;) {
        HANDLE w[2]; DWORD wr; ULONGLONG now;
        if (!pending) {
            ResetEvent(ev);
            if (!ReadDirectoryChangesW(dir, buf, 65536, r->recursive ? TRUE : FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE, NULL, &ov, NULL)) {
                EnterCriticalSection(&g_cs);
                cv_fail_win32(&rt->err, CV_E_IO_ERROR, GetLastError(), r->folder, "ReadDirectoryChangesW failed"); rt->has_err = 1;
                LeaveCriticalSection(&g_cs);
                emit_event(r->id, "error", r->folder, NULL, &rt->err);
                break;
            }
            pending = 1;
        }
        w[0] = ev; w[1] = rt->stop;
        wr = WaitForMultipleObjects(2, w, FALSE, 250);
        if (wr == WAIT_OBJECT_0 + 1) { CancelIo(dir); break; }
        if (wr == WAIT_OBJECT_0) {
            DWORD bytes = 0;
            pending = 0;
            if (!GetOverlappedResult(dir, &ov, &bytes, FALSE)) { if (GetLastError() == ERROR_NOTIFY_ENUM_DIR) bytes = 0; else break; }
            if (bytes == 0) { cv_error e; cv_fail(&e, CV_E_LIMIT_EXCEEDED, "directory change buffer overflow; some files may have been missed"); emit_event(r->id, "error", folder, NULL, &e); }
            else {
                FILE_NOTIFY_INFORMATION *fn = (FILE_NOTIFY_INFORMATION *)buf;
                for (;;) {
                    if (fn->Action == FILE_ACTION_ADDED || fn->Action == FILE_ACTION_RENAMED_NEW_NAME) {
                        wchar_t name[1024]; size_t nl = fn->FileNameLength / sizeof(wchar_t); char *rel, *full; size_t fl;
                        if (nl > 1000) nl = 1000;
                        memcpy(name, fn->FileName, nl * sizeof(wchar_t)); name[nl] = 0;
                        rel = cv_w_to_utf8(name);
                        if (rel) {
                            fl = strlen(folder) + strlen(rel) + 2; full = (char *)malloc(fl);
                            _snprintf(full, fl, "%s\\%s", folder, rel); full[fl - 1] = 0;
                            if (!is_tmp(full) && !inside(outdir ? outdir : "", full) && !jobs_is_output(full) && name_matches(r, full)) {
                                size_t k; int dup = 0;
                                for (k = 0; k < ncand; k++) if (!_stricmp(cands[k].path, full)) dup = 1;
                                if (!dup) {
                                    if (ncand == capcand) { size_t nc = capcand ? capcand * 2 : 16; cand_t *np = (cand_t *)realloc(cands, nc * sizeof *np); if (np) { cands = np; capcand = nc; } }
                                    if (ncand < capcand) { memset(&cands[ncand], 0, sizeof(cand_t)); cands[ncand].path = full; cands[ncand].first_seen = GetTickCount64(); cands[ncand].stable_since = cands[ncand].first_seen; ncand++; full = NULL; }
                                }
                            }
                            free(full); free(rel);
                        }
                    }
                    if (!fn->NextEntryOffset) break;
                    fn = (FILE_NOTIFY_INFORMATION *)((uint8_t *)fn + fn->NextEntryOffset);
                }
            }
        }
        /* stability check for every candidate */
        now = GetTickCount64();
        for (i = 0; i < ncand;) {
            cand_t *c = &cands[i]; WIN32_FILE_ATTRIBUTE_DATA a; wchar_t *wp = cv_wpath(c->path); int drop = 0;
            if (!wp || !GetFileAttributesExW(wp, GetFileExInfoStandard, &a)) {
                drop = 1;        /* deleted or renamed before it was stable */
            } else if (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) drop = 1;
            else {
                uint64_t sz = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
                if (sz != c->size || a.ftLastWriteTime.dwLowDateTime != c->mtime.dwLowDateTime || a.ftLastWriteTime.dwHighDateTime != c->mtime.dwHighDateTime) {
                    c->size = sz; c->mtime = a.ftLastWriteTime; c->stable_since = now;
                } else if (sz > 0 && now - c->stable_since >= 1500) {
                    HANDLE h = CreateFileW(wp, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                    if (h != INVALID_HANDLE_VALUE) {
                        cv_fileinfo fi; cv_error e; CloseHandle(h);
                        if (jobs_is_output(c->path)) drop = 1;
                        else if (cv_inspect_one(c->path, &fi, &e) == CV_OK) {
                            if (fi.targets & CV_TBIT(r->target)) {
                                touch(rt); emit_event(r->id, "detected", c->path, NULL, NULL);
                                submit(rt, c->path);
                            } else if (r->ninclude > 0) {
                                cv_error e2; cv_fail(&e2, CV_E_UNSUPPORTED_CONVERSION, "target not available for this file");
                                EnterCriticalSection(&g_cs); rt->failed++; LeaveCriticalSection(&g_cs);
                                emit_event(r->id, "failed", c->path, NULL, &e2);
                            }
                            cv_fileinfo_free(&fi);
                            drop = 1;
                        } else {
                            if (r->ninclude > 0) { EnterCriticalSection(&g_cs); rt->failed++; LeaveCriticalSection(&g_cs); emit_event(r->id, "failed", c->path, NULL, &e); }
                            drop = 1;
                        }
                    }
                }
                if (!drop && now - c->first_seen > 10 * 60 * 1000ULL) {
                    cv_error e; cv_fail(&e, CV_E_TIMEOUT, "file never became ready (10 min)");
                    EnterCriticalSection(&g_cs); rt->failed++; LeaveCriticalSection(&g_cs);
                    emit_event(r->id, "failed", c->path, NULL, &e);
                    drop = 1;
                }
            }
            free(wp);
            if (drop) { free(c->path); cands[i] = cands[ncand - 1]; ncand--; } else i++;
        }
    }
    if (pending) { DWORD b = 0; CancelIo(dir); GetOverlappedResult(dir, &ov, &b, TRUE); }   /* kernel may still own buf */
    CloseHandle(dir);
done:
    for (i = 0; i < ncand; i++) free(cands[i].path);
    free(cands); free(buf); free(folder); free(outdir); free(wfolder);
    CloseHandle(ev);
    if (InterlockedExchange(&rt->active, 0)) emit_event(r->id, "stopped", NULL, NULL, NULL);
    return 0;
}

static void stop_locked(void) {
    int i, leaked = 0; ULONGLONG t0;
    ensure_init();
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_nrt; i++) if (g_rt[i].stop) SetEvent(g_rt[i].stop);
    LeaveCriticalSection(&g_cs);
    t0 = GetTickCount64();
    for (i = 0; i < g_nrt; i++) {
        if (g_rt[i].thread) {
            ULONGLONG el = GetTickCount64() - t0; DWORD left = el >= 2000 ? 0 : (DWORD)(2000 - el);
            if (WaitForSingleObject(g_rt[i].thread, left) != WAIT_OBJECT_0) leaked = 1;
            else { CloseHandle(g_rt[i].thread); if (g_rt[i].stop) CloseHandle(g_rt[i].stop); }
        }
    }
    EnterCriticalSection(&g_cs);
    if (!leaked) { free(g_rt); settings_free(&g_cfg); }   /* otherwise leak: a live thread may still read them */
    g_rt = NULL; g_nrt = 0;
    if (leaked) memset(&g_cfg, 0, sizeof g_cfg);
    LeaveCriticalSection(&g_cs);
}

void watch_stop(void) {
    AcquireSRWLockExclusive(&g_ctl);
    stop_locked();
    ReleaseSRWLockExclusive(&g_ctl);
}

void watch_restart(const settings_t *s) {
    int i;
    AcquireSRWLockExclusive(&g_ctl);
    stop_locked();
    EnterCriticalSection(&g_cs);
    settings_clone(&g_cfg, s);
    g_nrt = g_cfg.nrules;
    g_rt = (rt_t *)calloc(g_nrt ? (size_t)g_nrt : 1, sizeof(rt_t));
    for (i = 0; i < g_nrt; i++) g_rt[i].rule = &g_cfg.rules[i];
    LeaveCriticalSection(&g_cs);
    for (i = 0; i < g_nrt; i++) {
        if (!g_rt[i].rule->enabled) continue;
        g_rt[i].stop = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_rt[i].thread = CreateThread(NULL, 0, watch_thread, &g_rt[i], 0, NULL);
    }
    ReleaseSRWLockExclusive(&g_ctl);
}

void watch_job_final(const char *rule_id, int ok, const char *input, const char *output, const cv_error *err) {
    int i;
    ensure_init();
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_nrt; i++) {
        if (!strcmp(g_rt[i].rule->id, rule_id)) {
            if (ok) g_rt[i].processed++; else g_rt[i].failed++;
            now_iso(g_rt[i].last);
            break;
        }
    }
    LeaveCriticalSection(&g_cs);
    emit_event(rule_id, ok ? "converted" : "failed", input, output, ok ? NULL : err);
}

yyjson_mut_val *watch_status_json(yyjson_mut_doc *d) {
    yyjson_mut_val *arr = yyjson_mut_arr(d); int i;
    ensure_init();
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_nrt; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "id", g_rt[i].rule->id);
        yyjson_mut_obj_add_bool(d, o, "active", g_rt[i].active != 0);
        yyjson_mut_obj_add_int(d, o, "processed", g_rt[i].processed);
        yyjson_mut_obj_add_int(d, o, "failed", g_rt[i].failed);
        if (g_rt[i].last[0]) yyjson_mut_obj_add_strcpy(d, o, "lastEventAt", g_rt[i].last); else yyjson_mut_obj_add_null(d, o, "lastEventAt");
        if (g_rt[i].has_err) yyjson_mut_obj_add_val(d, o, "error", cv_error_json(d, &g_rt[i].err));
        yyjson_mut_arr_add_val(arr, o);
    }
    LeaveCriticalSection(&g_cs);
    return arr;
}
