/* conversor_ipc dispatcher: every command of IPC contract section 3. */
#include "app.h"
#include <process.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_REQUEST (8u * 1024 * 1024)

static webview_t g_w;
static int g_dev;
static CRITICAL_SECTION g_cs;
static int g_inited, g_ready, g_stop;
static cv_inspect_result g_pending;           /* files received before app.ready */
static volatile LONG g_threads;

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_cs(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_cs); return TRUE; }
void ipc_early_init(void) { InitOnceExecuteOnce(&g_once, init_cs, NULL, NULL); g_inited = 1; }
void ipc_init(webview_t w, int dev_mode) {
    ipc_early_init();
    g_w = w; g_dev = dev_mode;
}

/* ----------------------------------------------------------------- replies */
static void reply_doc(const char *id, int status, yyjson_mut_doc *d, yyjson_mut_val *root) {
    char *s;
    yyjson_mut_doc_set_root(d, root);
    s = cv_json_dup(d);
    yyjson_mut_doc_free(d);
    if (!s) s = _strdup("{\"code\":\"internal\",\"message\":\"serialisation failed\"}");
    webview_return(g_w, id, status, s);
    free(s);
}
static void reply_err(const char *id, const cv_error *e) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    reply_doc(id, 1, d, cv_error_json(d, e));
}
static void reply_code(const char *id, cv_code c, const char *msg) {
    cv_error e; cv_fail(&e, c, "%s", msg);
    reply_err(id, &e);
}
static void reply_empty(const char *id) { webview_return(g_w, id, 0, "{}"); }

static cv_code bad_field(cv_error *e, const char *field, const char *msg) {
    cv_fail(e, CV_E_INVALID_REQUEST, "%s", msg);
    strncpy(e->field, field, sizeof e->field - 1);
    return CV_E_INVALID_REQUEST;
}

/* ---------------------------------------------------------------- threading */
typedef struct {
    char *id;
    yyjson_doc *doc;
    yyjson_val *payload;
    yyjson_doc *edoc;
    char **paths; size_t npaths; int recursive;
    char *source, *drop_id;
    int pick_folder;              /* deferred pickers: 1 = folder dialog */
    int pick_output;              /* deferred pickers: 1 = output.pickFolder */
    char *pick_filter, *pick_initial;
} async_t;
static void async_free(async_t *a) {
    size_t i;
    free(a->id); yyjson_doc_free(a->doc); yyjson_doc_free(a->edoc);
    for (i = 0; i < a->npaths; i++) free(a->paths[i]);
    free(a->paths); free(a->source); free(a->drop_id); free(a->pick_filter); free(a->pick_initial);
    free(a);
}

typedef void (*async_fn)(async_t *);
typedef struct { async_t *a; async_fn fn; } thread_arg;

static unsigned __stdcall thread_main(void *p) {
    thread_arg *t = (thread_arg *)p;
    cv_wic_init_thread();
    t->fn(t->a);
    free(t);
    InterlockedDecrement(&g_threads);
    return 0;
}

static void run_async(async_t *a, async_fn fn) {
    thread_arg *t = (thread_arg *)malloc(sizeof *t); HANDLE h;
    t->a = a; t->fn = fn;
    InterlockedIncrement(&g_threads);
    h = (HANDLE)_beginthreadex(NULL, 0, thread_main, t, 0, NULL);
    if (!h) { InterlockedDecrement(&g_threads); fn(a); free(t); return; }
    CloseHandle(h);
}

/* --------------------------------------------------------- received files */
static void add_pending(cv_inspect_result *r) {
    size_t i;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < r->nfiles; i++) {
        if (g_pending.nfiles == g_pending.capfiles) {
            size_t nc = g_pending.capfiles ? g_pending.capfiles * 2 : 16; cv_fileinfo *p = (cv_fileinfo *)realloc(g_pending.files, nc * sizeof *p);
            if (!p) break;
            g_pending.files = p; g_pending.capfiles = nc;
        }
        g_pending.files[g_pending.nfiles++] = r->files[i];
        memset(&r->files[i], 0, sizeof r->files[i]);
    }
    LeaveCriticalSection(&g_cs);
}

void ipc_files_received(const char *source, const char *drop_id, cv_inspect_result *r, const cv_error *err) {
    int ready;
    EnterCriticalSection(&g_cs);
    ready = g_ready;
    LeaveCriticalSection(&g_cs);
    if (!ready && strcmp(source, "drop") != 0) { add_pending(r); return; }
    {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = cv_inspect_json(d, r);
        yyjson_mut_obj_add_str(d, o, "source", source);
        if (drop_id) yyjson_mut_obj_add_strcpy(d, o, "dropId", drop_id);
        if (err && err->code) yyjson_mut_obj_add_val(d, o, "error", cv_error_json(d, err));
        events_emit_doc("files.received", d, o);
        yyjson_mut_doc_free(d);
    }
}

static void received_thread(async_t *a) {
    cv_inspect_result r; cv_error e; cv_error_clear(&e);
    cv_inspect_paths((const char *const *)a->paths, a->npaths, a->recursive, NULL, &r);
    if (!strcmp(a->source, "drop") && a->npaths == 0) { e.code = CV_E_UNSUPPORTED_FORMAT; strcpy(e.message, "no file paths could be resolved from the drop"); }
    ipc_files_received(a->source, a->drop_id, &r, e.code ? &e : NULL);
    cv_inspect_result_free(&r);
    async_free(a);
}

void ipc_received_paths(const char *source, char **paths, size_t n, int recursive) {
    /* takes a copy; caller keeps ownership of `paths`. For drops, drop id travels in source "drop:<id>". */
    async_t *a = (async_t *)calloc(1, sizeof *a); size_t i; const char *colon = strchr(source, ':');
    a->npaths = n; a->paths = (char **)calloc(n ? n : 1, sizeof(char *));
    for (i = 0; i < n; i++) a->paths[i] = _strdup(paths[i]);
    if (colon) { a->source = (char *)calloc(1, (size_t)(colon - source) + 1); memcpy(a->source, source, (size_t)(colon - source)); a->drop_id = _strdup(colon + 1); }
    else a->source = _strdup(source);
    a->recursive = recursive;
    run_async(a, received_thread);
}

/* ---------------------------------------------------------------- commands */
static int get_paths(yyjson_val *payload, const char *key, char ***out, size_t *n, cv_error *err) {
    yyjson_val *arr = yyjson_obj_get(payload, key), *it; size_t i, max, k = 0;
    if (!arr || !yyjson_is_arr(arr)) { bad_field(err, key, "must be an array of strings"); return 0; }
    if (yyjson_arr_size(arr) > CV_MAX_FILES) { bad_field(err, key, "too many paths"); return 0; }
    *out = (char **)calloc(yyjson_arr_size(arr) ? yyjson_arr_size(arr) : 1, sizeof(char *));
    yyjson_arr_foreach(arr, i, max, it) {
        if (!yyjson_is_str(it) || !*yyjson_get_str(it)) { size_t j; for (j = 0; j < k; j++) free((*out)[j]); free(*out); *out = NULL; bad_field(err, key, "path must be a non-empty string"); return 0; }
        (*out)[k++] = _strdup(yyjson_get_str(it));
    }
    *n = k;
    return 1;
}
static void free_paths(char **p, size_t n) { size_t i; for (i = 0; i < n; i++) free(p[i]); free(p); }

static void respond_inspect(const char *id, cv_inspect_result *r) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    reply_doc(id, 0, d, cv_inspect_json(d, r));
}

static void cmd_inspect(async_t *a) {
    cv_error e; char **paths = NULL; size_t n = 0; cv_inspect_result r; yyjson_val *rv = yyjson_obj_get(a->payload, "recursive"); int rec = 1;
    if (rv) { if (!yyjson_is_bool(rv)) { bad_field(&e, "recursive", "must be a boolean"); reply_err(a->id, &e); async_free(a); return; } rec = yyjson_get_bool(rv); }
    if (!get_paths(a->payload, "paths", &paths, &n, &e)) { reply_err(a->id, &e); async_free(a); return; }
    cv_inspect_paths((const char *const *)paths, n, rec, NULL, &r);
    respond_inspect(a->id, &r);
    cv_inspect_result_free(&r); free_paths(paths, n);
    async_free(a);
}

static void cmd_pick_expand(async_t *a) {
    cv_inspect_result r;
    cv_inspect_paths((const char *const *)a->paths, a->npaths, a->recursive, NULL, &r);
    respond_inspect(a->id, &r);
    cv_inspect_result_free(&r);
    async_free(a);
}

static void cmd_caps(async_t *a) {
    char lo[1100]; yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    settings_get_lo_path(lo, sizeof lo);
    reply_doc(a->id, 0, d, cv_capabilities_json(d, lo[0] ? lo : NULL, shell_menu_registered()));
    async_free(a);
}

static void cmd_ready(async_t *a) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d); settings_t s; char lo[1100];
    cv_inspect_result pend;
    settings_snapshot(&s);
    settings_get_lo_path(lo, sizeof lo);
    yyjson_mut_obj_add_int(d, o, "protocol", 1);
    yyjson_mut_obj_add_str(d, o, "version", CV_APP_VERSION);
    yyjson_mut_obj_add_bool(d, o, "devMode", g_dev != 0);
    yyjson_mut_obj_add_val(d, o, "capabilities", cv_capabilities_json(d, lo[0] ? lo : NULL, shell_menu_registered()));
    yyjson_mut_obj_add_val(d, o, "settings", settings_to_json(d, &s));
    settings_free(&s);
    EnterCriticalSection(&g_cs);
    pend = g_pending; memset(&g_pending, 0, sizeof g_pending);
    g_ready = 1;
    LeaveCriticalSection(&g_cs);
    {
        yyjson_mut_val *arr = yyjson_mut_arr(d); size_t i;
        for (i = 0; i < pend.nfiles; i++) yyjson_mut_arr_add_val(arr, cv_fileinfo_json(d, &pend.files[i]));
        yyjson_mut_obj_add_val(d, o, "pendingFiles", arr);
        cv_inspect_result_free(&pend);
    }
    yyjson_mut_obj_add_val(d, o, "activeJobs", jobs_active_json(d));
    reply_doc(a->id, 0, d, o);
    events_mark_ready();
    async_free(a);
}

static cv_code parse_outspec(yyjson_val *o, cv_outspec *out, cv_error *err) {
    yyjson_val *v; const char *s;
    memset(out, 0, sizeof *out);
    if (!o || !yyjson_is_obj(o)) return bad_field(err, "output", "output is required");
    v = yyjson_obj_get(o, "mode"); s = v ? yyjson_get_str(v) : NULL;
    if (s && !strcmp(s, "same_folder")) out->mode = 0; else if (s && !strcmp(s, "folder")) out->mode = 1; else return bad_field(err, "output.mode", "invalid mode");
    v = yyjson_obj_get(o, "folder");
    if (v && !yyjson_is_null(v)) {
        s = yyjson_get_str(v);
        if (!s || strlen(s) >= sizeof out->folder) return bad_field(err, "output.folder", "invalid folder");
        strcpy(out->folder, s);
    }
    v = yyjson_obj_get(o, "conflict"); s = v ? yyjson_get_str(v) : "rename";
    if (!s) return bad_field(err, "output.conflict", "invalid conflict");
    if (!strcmp(s, "rename")) out->conflict = 0; else if (!strcmp(s, "overwrite")) out->conflict = 1; else if (!strcmp(s, "skip")) out->conflict = 2; else return bad_field(err, "output.conflict", "invalid conflict");
    if (out->mode == 1) {
        if (!out->folder[0]) return bad_field(err, "output.folder", "folder is required when mode is folder");
        if (cv_ensure_dir(out->folder, err) != CV_OK) { strncpy(err->field, "output.folder", sizeof err->field - 1); return err->code; }
    }
    return CV_OK;
}

static void cmd_convert_start(async_t *a) {
    cv_error e; yyjson_val *jobs = yyjson_obj_get(a->payload, "jobs"), *jv; size_t i, max; int n; job_request *reqs = NULL; settings_t s; cv_outspec out;
    int built = 0; cv_code rc = CV_OK;
    cv_error_clear(&e);
    if (!jobs || !yyjson_is_arr(jobs) || yyjson_arr_size(jobs) == 0 || yyjson_arr_size(jobs) > CV_MAX_FILES) { bad_field(&e, "jobs", "jobs must be a non-empty array (max 10000)"); reply_err(a->id, &e); async_free(a); return; }
    n = (int)yyjson_arr_size(jobs);
    settings_snapshot(&s);
    reqs = (job_request *)calloc((size_t)n, sizeof *reqs);
    yyjson_arr_foreach(jobs, i, max, jv) {
        job_request *r = &reqs[i]; yyjson_val *in, *t, *o, *it; size_t k, mk; cv_job cj; char fld[48];
        _snprintf(fld, sizeof fld - 1, "jobs[%u]", (unsigned)i); fld[47] = 0;
        if (!yyjson_is_obj(jv)) { rc = bad_field(&e, fld, "job must be an object"); break; }
        in = yyjson_obj_get(jv, "inputs"); t = yyjson_obj_get(jv, "target");
        if (!in || !yyjson_is_arr(in) || yyjson_arr_size(in) == 0 || yyjson_arr_size(in) > CV_MAX_FILES) { rc = bad_field(&e, fld, "inputs must be a non-empty array"); break; }
        if (!t || !yyjson_is_str(t) || !cv_target_parse(yyjson_get_str(t), &r->target)) { rc = bad_field(&e, fld, "invalid target"); break; }
        r->inputs = (char **)calloc(yyjson_arr_size(in), sizeof(char *));
        yyjson_arr_foreach(in, k, mk, it) {
            if (!yyjson_is_str(it) || !*yyjson_get_str(it)) { rc = bad_field(&e, fld, "input must be a non-empty string"); break; }
            r->inputs[r->n_inputs++] = _strdup(yyjson_get_str(it));
        }
        if (rc != CV_OK) { built = (int)i + 1; break; }
        r->opts = s.defaults;
        o = yyjson_obj_get(jv, "options");
        if (o && (rc = cv_options_apply_json(&r->opts, o, &e)) != CV_OK) { built = (int)i + 1; break; }
        cj.inputs = (const char *const *)r->inputs; cj.n_inputs = r->n_inputs; cj.target = r->target; cj.opts = r->opts;
        if ((rc = cv_validate_job(&cj, &e)) != CV_OK) { built = (int)i + 1; break; }
        built = (int)i + 1;
    }
    if (rc != CV_OK) {
        int fi = (int)i; /* index of the failing job */
        e.job_index = fi;
        reply_err(a->id, &e);
    } else if ((rc = parse_outspec(yyjson_obj_get(a->payload, "output"), &out, &e)) != CV_OK) {
        reply_err(a->id, &e);
    } else {
        char batch[16]; char (*ids)[16] = (char (*)[16])calloc((size_t)n, 16); yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d); int k;
        jobs_submit(reqs, n, &out, s.lo_path, NULL, batch, ids);
        yyjson_mut_obj_add_strcpy(d, o, "batchId", batch);
        for (k = 0; k < n; k++) yyjson_mut_arr_add_strcpy(d, arr, ids[k]);
        yyjson_mut_obj_add_val(d, o, "jobIds", arr);
        free(ids);
        reply_doc(a->id, 0, d, o);
    }
    { int k; (void)built; for (k = 0; k < n; k++) jobs_free_request(&reqs[k]); free(reqs); }
    settings_free(&s);
    async_free(a);
}

static void cmd_settings_set(async_t *a) {
    cv_error e; settings_t norm; yyjson_val *sv = yyjson_obj_get(a->payload, "settings");
    cv_error_clear(&e);
    if (!sv) { bad_field(&e, "settings", "settings is required"); reply_err(a->id, &e); async_free(a); return; }
    if (settings_replace(sv, &norm, &e) != CV_OK) { reply_err(a->id, &e); async_free(a); return; }
    jobs_set_parallel(norm.max_parallel);
    watch_restart(&norm);
    {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        reply_doc(a->id, 0, d, settings_to_json(d, &norm));
    }
    settings_free(&norm);
    async_free(a);
}

/* shell.reveal on the UI thread */
static void reveal(const char *path, const char *id) {
    wchar_t *w = cv_wpath(path); PIDLIST_ABSOLUTE pidl = NULL; DWORD attr;
    if (!w) { reply_code(id, CV_E_INVALID_REQUEST, "invalid path"); return; }
    attr = GetFileAttributesW(w);
    if (attr == INVALID_FILE_ATTRIBUTES) { cv_error e; cv_fail_win32(&e, CV_E_IO_ERROR, GetLastError(), path, "path not found"); free(w); reply_err(id, &e); return; }
    { wchar_t *shown = w; if (!wcsncmp(shown, L"\\\\?\\", 4)) shown += 4; if (SUCCEEDED(SHParseDisplayName(shown, NULL, &pidl, 0, NULL)) && pidl) {
        HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
        CoTaskMemFree(pidl);
        free(w);
        if (FAILED(hr)) { cv_error e; cv_fail(&e, CV_E_INTERNAL, "cannot open Explorer"); e.hresult = (long)hr; reply_err(id, &e); return; }
        reply_empty(id);
        return;
    } }
    free(w);
    reply_code(id, CV_E_INTERNAL, "cannot resolve path");
}

static void cmd_open(const char *id, const char *path) {
    wchar_t *w; DWORD attr; HINSTANCE r;
    if (!jobs_is_output(path)) { reply_code(id, CV_E_ACCESS_DENIED, "only outputs produced by this session can be opened"); return; }
    w = cv_wpath(path);
    attr = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    if (attr == INVALID_FILE_ATTRIBUTES) { free(w); reply_code(id, CV_E_NOT_FOUND, "file not found"); return; }
    { wchar_t *shown = w; if (!wcsncmp(shown, L"\\\\?\\", 4)) shown += 4; r = ShellExecuteW(NULL, L"open", shown, NULL, NULL, SW_SHOWNORMAL); }
    free(w);
    if ((INT_PTR)r <= 32) { cv_error e; cv_fail(&e, CV_E_IO_ERROR, "ShellExecute failed (%d)", (int)(INT_PTR)r); e.win32 = (DWORD)(INT_PTR)r; reply_err(id, &e); return; }
    reply_empty(id);
}

/* ------------------------------------------------------------- pickers */
/* Modal dialogs are opened from a webview_dispatch callback instead of inside the bound
 * callback: the bound callback runs inside WebView2's WebMessageReceived handler, and a
 * nested modal loop there can stall the WebView. The dialog still runs on the UI thread. */
static void pick_on_ui(webview_t w, void *arg) {
    async_t *a = (async_t *)arg; char **paths = NULL; size_t n = 0;
    HWND owner = (HWND)webview_get_window(w);
    if (a->pick_output) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d);
        picker_open(owner, 1, "all", a->pick_initial, L"Selecionar pasta de saída", &paths, &n);
        if (n > 0) yyjson_mut_obj_add_strcpy(d, o, "path", paths[0]); else yyjson_mut_obj_add_null(d, o, "path");
        picker_free(paths, n);
        reply_doc(a->id, 0, d, o);
        async_free(a);
        return;
    }
    picker_open(owner, a->pick_folder, a->pick_filter, NULL, a->pick_folder ? L"Selecionar pasta" : L"Selecionar arquivos", &paths, &n);
    a->paths = paths; a->npaths = n;
    run_async(a, cmd_pick_expand);
}

/* ---------------------------------------------------------------- dispatch */
void ipc_on_call(const char *id, const char *req, void *arg) {
    yyjson_doc *doc; yyjson_val *root, *cmdv, *payload; const char *cmd; cv_error e; async_t *a; (void)arg;
    cv_error_clear(&e);
    if (g_stop) { reply_code(id, CV_E_BUSY, "shutting down"); return; }
    if (strlen(req) > MAX_REQUEST) { reply_code(id, CV_E_INVALID_REQUEST, "request exceeds 8 MiB"); return; }
    doc = yyjson_read(req, strlen(req), 0);
    root = doc ? yyjson_doc_get_root(doc) : NULL;
    if (!root || !yyjson_is_arr(root) || yyjson_arr_size(root) < 1) { yyjson_doc_free(doc); reply_code(id, CV_E_INVALID_REQUEST, "malformed request"); return; }
    cmdv = yyjson_arr_get(root, 0);
    cmd = yyjson_get_str(cmdv);
    payload = yyjson_arr_get(root, 1);
    if (!cmd) { yyjson_doc_free(doc); reply_code(id, CV_E_INVALID_REQUEST, "command must be a string"); return; }
    if (!payload || yyjson_is_null(payload)) payload = NULL;
    else if (!yyjson_is_obj(payload)) { yyjson_doc_free(doc); reply_code(id, CV_E_INVALID_REQUEST, "payload must be an object"); return; }
    a = (async_t *)calloc(1, sizeof *a);
    a->id = _strdup(id); a->doc = doc;
    if (!payload) { a->edoc = yyjson_read("{}", 2, 0); a->payload = yyjson_doc_get_root(a->edoc); }
    else a->payload = payload;
#define ASYNC_DONE() async_free(a)

    if (!strcmp(cmd, "app.ready")) {
        yyjson_val *p = yyjson_obj_get(a->payload, "protocol");
        if (!p || !yyjson_is_num(p)) { bad_field(&e, "protocol", "protocol must be a number"); reply_err(id, &e); ASYNC_DONE(); return; }
        if ((int)yyjson_get_num(p) != 1) { reply_code(id, CV_E_PROTOCOL_MISMATCH, "unsupported protocol version"); ASYNC_DONE(); return; }
        run_async(a, cmd_ready);
    } else if (!strcmp(cmd, "app.getCapabilities")) run_async(a, cmd_caps);
    else if (!strcmp(cmd, "files.inspect")) run_async(a, cmd_inspect);
    else if (!strcmp(cmd, "files.pick")) {
        yyjson_val *m = yyjson_obj_get(a->payload, "mode"), *f = yyjson_obj_get(a->payload, "filter"), *rv = yyjson_obj_get(a->payload, "recursive");
        const char *ms = m ? yyjson_get_str(m) : NULL, *fs = f ? yyjson_get_str(f) : "all"; int folder, rec = 1;
        if (!ms || (strcmp(ms, "files") && strcmp(ms, "folder"))) { bad_field(&e, "mode", "mode must be files or folder"); reply_err(id, &e); ASYNC_DONE(); return; }
        if (!fs || (strcmp(fs, "all") && strcmp(fs, "images") && strcmp(fs, "documents") && strcmp(fs, "data") && strcmp(fs, "text"))) { bad_field(&e, "filter", "invalid filter"); reply_err(id, &e); ASYNC_DONE(); return; }
        if (rv) { if (!yyjson_is_bool(rv)) { bad_field(&e, "recursive", "must be a boolean"); reply_err(id, &e); ASYNC_DONE(); return; } rec = yyjson_get_bool(rv); }
        folder = !strcmp(ms, "folder");
        a->pick_folder = folder; a->pick_filter = _strdup(fs); a->recursive = rec;
        webview_dispatch(g_w, pick_on_ui, a);
    } else if (!strcmp(cmd, "output.pickFolder")) {
        yyjson_val *ini = yyjson_obj_get(a->payload, "initial");
        a->pick_output = 1;
        if (ini && yyjson_is_str(ini) && *yyjson_get_str(ini)) a->pick_initial = _strdup(yyjson_get_str(ini));
        webview_dispatch(g_w, pick_on_ui, a);
    } else if (!strcmp(cmd, "window.control")) {
        yyjson_val *ac = yyjson_obj_get(a->payload, "action");
        const char *as = ac ? yyjson_get_str(ac) : NULL;
        if (!as || chrome_control(as) != 0) { bad_field(&e, "action", "action must be state, minimize, toggleMaximize or close"); reply_err(id, &e); }
        else {
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_bool(d, o, "maximized", chrome_is_maximized() != 0);
            reply_doc(id, 0, d, o);
        }
        ASYNC_DONE();
    } else if (!strcmp(cmd, "convert.start")) run_async(a, cmd_convert_start);
    else if (!strcmp(cmd, "convert.cancel")) {
        yyjson_val *b = yyjson_obj_get(a->payload, "batchId"), *j = yyjson_obj_get(a->payload, "jobId");
        const char *bs = b ? yyjson_get_str(b) : NULL, *js = j ? yyjson_get_str(j) : NULL;
        if (!bs && !js) { bad_field(&e, "batchId", "batchId or jobId is required"); reply_err(id, &e); }
        else {
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_int(d, o, "cancelled", jobs_cancel(bs, js));
            reply_doc(id, 0, d, o);
        }
        ASYNC_DONE();
    } else if (!strcmp(cmd, "settings.get")) {
        settings_t s; yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        settings_snapshot(&s);
        reply_doc(id, 0, d, settings_to_json(d, &s));
        settings_free(&s);
        ASYNC_DONE();
    } else if (!strcmp(cmd, "settings.set")) run_async(a, cmd_settings_set);
    else if (!strcmp(cmd, "shell.contextMenu.set")) {
        yyjson_val *en = yyjson_obj_get(a->payload, "enabled");
        if (!en || !yyjson_is_bool(en)) { bad_field(&e, "enabled", "enabled must be a boolean"); reply_err(id, &e); }
        else {
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d);
            shell_menu_set(yyjson_get_bool(en));
            yyjson_mut_obj_add_bool(d, o, "registered", shell_menu_registered() != 0);
            reply_doc(id, 0, d, o);
        }
        ASYNC_DONE();
    } else if (!strcmp(cmd, "shell.reveal") || !strcmp(cmd, "shell.open")) {
        yyjson_val *p = yyjson_obj_get(a->payload, "path");
        if (!p || !yyjson_is_str(p) || !*yyjson_get_str(p)) { bad_field(&e, "path", "path must be a non-empty string"); reply_err(id, &e); }
        else if (!strcmp(cmd, "shell.reveal")) reveal(yyjson_get_str(p), id);
        else cmd_open(id, yyjson_get_str(p));
        ASYNC_DONE();
    } else if (!strcmp(cmd, "watch.status")) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_val(d, o, "rules", watch_status_json(d));
        reply_doc(id, 0, d, o);
        ASYNC_DONE();
    } else {
        reply_code(id, CV_E_UNKNOWN_COMMAND, "unknown command");
        ASYNC_DONE();
    }
#undef ASYNC_DONE
}

void ipc_shutdown(void) {
    DWORD t0 = GetTickCount();
    g_stop = 1;
    while (g_threads > 0 && GetTickCount() - t0 < 2000) Sleep(20);
}
