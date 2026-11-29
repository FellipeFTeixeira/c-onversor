/* Settings model, validation and persistence (%APPDATA%\C-onversor\settings.json). */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static CRITICAL_SECTION g_cs;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static settings_t g_settings;
static int g_loaded;

static BOOL CALLBACK init_cs(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_cs); return TRUE; }
static void lock(void) { InitOnceExecuteOnce(&g_once, init_cs, NULL, NULL); EnterCriticalSection(&g_cs); }
static void unlock(void) { LeaveCriticalSection(&g_cs); }

static void default_output(cv_outspec *o) { memset(o, 0, sizeof *o); o->mode = 0; o->conflict = 0; }

void settings_init_defaults(settings_t *s) {
    memset(s, 0, sizeof *s);
    default_output(&s->output);
    cv_options_defaults(&s->defaults);
    s->max_parallel = 2;
    s->ui_json = _strdup("{}");
}

static void rule_free(watch_rule *r) {
    int i;
    for (i = 0; i < r->ninclude; i++) free(r->include[i]);
    free(r->include); free(r->options_json);
    memset(r, 0, sizeof *r);
}

void settings_free(settings_t *s) {
    int i;
    for (i = 0; i < s->nrules; i++) rule_free(&s->rules[i]);
    free(s->rules); free(s->lo_path); free(s->ui_json);
    memset(s, 0, sizeof *s);
}

static void rule_clone(watch_rule *d, const watch_rule *s) {
    int i;
    *d = *s;
    d->include = s->ninclude ? (char **)calloc((size_t)s->ninclude, sizeof(char *)) : NULL;
    for (i = 0; i < s->ninclude; i++) d->include[i] = _strdup(s->include[i]);
    d->options_json = s->options_json ? _strdup(s->options_json) : NULL;
}

void settings_clone(settings_t *d, const settings_t *s) {
    int i;
    *d = *s;
    d->lo_path = s->lo_path ? _strdup(s->lo_path) : NULL;
    d->ui_json = s->ui_json ? _strdup(s->ui_json) : _strdup("{}");
    d->rules = s->nrules ? (watch_rule *)calloc((size_t)s->nrules, sizeof(watch_rule)) : NULL;
    for (i = 0; i < s->nrules; i++) rule_clone(&d->rules[i], &s->rules[i]);
}

/* ------------------------------------------------------------------ parsing */
static cv_code bad(cv_error *e, const char *field, const char *msg) {
    cv_fail(e, CV_E_INVALID_REQUEST, "%s", msg);
    if (e) strncpy(e->field, field, sizeof e->field - 1);
    return CV_E_INVALID_REQUEST;
}

static cv_code parse_output(yyjson_val *o, cv_outspec *out, const char *field, cv_error *err) {
    yyjson_val *v;
    if (!o || yyjson_is_null(o)) return CV_OK;
    if (!yyjson_is_obj(o)) return bad(err, field, "output must be an object");
    v = yyjson_obj_get(o, "mode");
    if (v) {
        const char *s = yyjson_get_str(v);
        if (s && !strcmp(s, "same_folder")) out->mode = 0; else if (s && !strcmp(s, "folder")) out->mode = 1; else return bad(err, field, "invalid output mode");
    }
    v = yyjson_obj_get(o, "folder");
    if (v && !yyjson_is_null(v)) {
        const char *s = yyjson_get_str(v);
        if (!s || strlen(s) >= sizeof out->folder) return bad(err, field, "invalid output folder");
        strcpy(out->folder, s);
    } else if (v) out->folder[0] = 0;
    v = yyjson_obj_get(o, "conflict");
    if (v) {
        const char *s = yyjson_get_str(v);
        if (s && !strcmp(s, "rename")) out->conflict = 0; else if (s && !strcmp(s, "overwrite")) out->conflict = 1; else if (s && !strcmp(s, "skip")) out->conflict = 2; else return bad(err, field, "invalid conflict policy");
    }
    if (out->mode == 1 && !out->folder[0]) return bad(err, field, "folder is required when mode is folder");
    return CV_OK;
}

static int next_rule_id(const settings_t *s) {
    int i, mx = 0;
    for (i = 0; i < s->nrules; i++) if (s->rules[i].id[0] == 'w' && s->rules[i].id[1] == '_') { int n = atoi(s->rules[i].id + 2); if (n > mx) mx = n; }
    return mx + 1;
}

cv_code settings_from_json(yyjson_val *root, settings_t *out, cv_error *err) {
    yyjson_val *v; cv_code rc;
    settings_init_defaults(out);
    if (!root || !yyjson_is_obj(root)) { settings_free(out); return bad(err, "settings", "settings must be an object"); }
    v = yyjson_obj_get(root, "output");
    if (v && (rc = parse_output(v, &out->output, "settings.output", err)) != CV_OK) goto fail;
    v = yyjson_obj_get(root, "defaults");
    if (v && !yyjson_is_null(v)) {
        if (!yyjson_is_obj(v)) { rc = bad(err, "settings.defaults", "defaults must be an object"); goto fail; }
        if ((rc = cv_options_apply_json(&out->defaults, v, err)) != CV_OK) { if (err) { char t[64]; _snprintf(t, sizeof t - 1, "settings.defaults.%s", err->field + (strncmp(err->field, "options.", 8) ? 0 : 8)); t[63] = 0; strcpy(err->field, t); } goto fail; }
    }
    v = yyjson_obj_get(root, "maxParallelJobs");
    if (v) {
        if (!yyjson_is_num(v)) { rc = bad(err, "settings.maxParallelJobs", "maxParallelJobs must be a number"); goto fail; }
        out->max_parallel = (int)yyjson_get_num(v);
        if (out->max_parallel < 1) out->max_parallel = 1;
        if (out->max_parallel > 4) out->max_parallel = 4;
    }
    v = yyjson_obj_get(root, "libreofficePath");
    if (v && !yyjson_is_null(v)) {
        const char *s = yyjson_get_str(v);
        if (!s || strlen(s) > 1000) { rc = bad(err, "settings.libreofficePath", "invalid libreofficePath"); goto fail; }
        if (*s) out->lo_path = _strdup(s);
    }
    v = yyjson_obj_get(root, "ui");
    if (v && !yyjson_is_null(v)) {
        char *t;
        if (!yyjson_is_obj(v)) { rc = bad(err, "settings.ui", "ui must be an object"); goto fail; }
        t = yyjson_val_write(v, 0, NULL);
        if (!t || strlen(t) > 16 * 1024) { free(t); rc = bad(err, "settings.ui", "ui exceeds 16 KiB"); goto fail; }
        free(out->ui_json); out->ui_json = _strdup(t); free(t);
    }
    v = yyjson_obj_get(root, "watchRules");
    if (v && !yyjson_is_null(v)) {
        size_t i, max; yyjson_val *r;
        if (!yyjson_is_arr(v) || yyjson_arr_size(v) > 64) { rc = bad(err, "settings.watchRules", "watchRules must be an array (max 64)"); goto fail; }
        out->rules = (watch_rule *)calloc(yyjson_arr_size(v) ? yyjson_arr_size(v) : 1, sizeof(watch_rule));
        yyjson_arr_foreach(v, i, max, r) {
            watch_rule *w = &out->rules[out->nrules]; yyjson_val *f; char fld[48]; cv_target t;
            _snprintf(fld, sizeof fld - 1, "settings.watchRules[%u]", (unsigned)i); fld[47] = 0;
            if (!yyjson_is_obj(r)) { rc = bad(err, fld, "rule must be an object"); goto fail; }
            out->nrules++;
            w->enabled = 1; w->recursive = 0; w->target = CV_T_PNG;
            f = yyjson_obj_get(r, "id"); if (f && yyjson_is_str(f) && strlen(yyjson_get_str(f)) < sizeof w->id) strcpy(w->id, yyjson_get_str(f));
            f = yyjson_obj_get(r, "name"); if (f && yyjson_is_str(f)) strncpy(w->name, yyjson_get_str(f), sizeof w->name - 1);
            f = yyjson_obj_get(r, "enabled"); if (f) { if (!yyjson_is_bool(f)) { rc = bad(err, fld, "enabled must be boolean"); goto fail; } w->enabled = yyjson_get_bool(f); }
            f = yyjson_obj_get(r, "recursive"); if (f) { if (!yyjson_is_bool(f)) { rc = bad(err, fld, "recursive must be boolean"); goto fail; } w->recursive = yyjson_get_bool(f); }
            f = yyjson_obj_get(r, "folder");
            if (!f || !yyjson_is_str(f) || !*yyjson_get_str(f) || strlen(yyjson_get_str(f)) >= sizeof w->folder) { rc = bad(err, fld, "folder is required"); goto fail; }
            strcpy(w->folder, yyjson_get_str(f));
            f = yyjson_obj_get(r, "target");
            if (!f || !yyjson_is_str(f) || !cv_target_parse(yyjson_get_str(f), &t)) { rc = bad(err, fld, "invalid target"); goto fail; }
            w->target = t;
            f = yyjson_obj_get(r, "include");
            if (f && !yyjson_is_null(f)) {
                size_t j, m2; yyjson_val *g;
                if (!yyjson_is_arr(f) || yyjson_arr_size(f) > 64) { rc = bad(err, fld, "include must be an array"); goto fail; }
                w->include = (char **)calloc(yyjson_arr_size(f) ? yyjson_arr_size(f) : 1, sizeof(char *));
                yyjson_arr_foreach(f, j, m2, g) {
                    if (!yyjson_is_str(g) || strlen(yyjson_get_str(g)) > 200) { rc = bad(err, fld, "invalid include pattern"); goto fail; }
                    w->include[w->ninclude++] = _strdup(yyjson_get_str(g));
                }
            }
            f = yyjson_obj_get(r, "options");
            if (f && !yyjson_is_null(f)) {
                cv_options tmp = out->defaults;
                if ((rc = cv_options_apply_json(&tmp, f, err)) != CV_OK) goto fail;
                w->options_json = yyjson_val_write(f, 0, NULL);
            }
            /* default output: <folder>\convertidos */
            w->output.mode = 1; w->output.conflict = 0;
            _snprintf(w->output.folder, sizeof w->output.folder - 1, "%s\\convertidos", w->folder);
            f = yyjson_obj_get(r, "output");
            if (f && (rc = parse_output(f, &w->output, fld, err)) != CV_OK) goto fail;
        }
        /* ids: assign to empty or duplicate ones */
        {
            int a, b, nid = next_rule_id(out);
            for (a = 0; a < out->nrules; a++) {
                int dup = out->rules[a].id[0] == 0 || strncmp(out->rules[a].id, "w_", 2) != 0;
                for (b = 0; b < a && !dup; b++) if (!strcmp(out->rules[a].id, out->rules[b].id)) dup = 1;
                if (dup) _snprintf(out->rules[a].id, sizeof out->rules[a].id - 1, "w_%d", nid++);
            }
        }
    }
    return CV_OK;
fail:
    settings_free(out);
    return rc;
}

yyjson_mut_val *settings_to_json(yyjson_mut_doc *d, const settings_t *s) {
    yyjson_mut_val *o = yyjson_mut_obj(d), *out = yyjson_mut_obj(d), *rules = yyjson_mut_arr(d); int i;
    static const char *modes[] = {"same_folder", "folder"}; static const char *cf[] = {"rename", "overwrite", "skip"};
    yyjson_mut_obj_add_int(d, o, "version", 1);
    yyjson_mut_obj_add_str(d, out, "mode", modes[s->output.mode]);
    if (s->output.folder[0]) yyjson_mut_obj_add_strcpy(d, out, "folder", s->output.folder); else yyjson_mut_obj_add_null(d, out, "folder");
    yyjson_mut_obj_add_str(d, out, "conflict", cf[s->output.conflict]);
    yyjson_mut_obj_add_val(d, o, "output", out);
    yyjson_mut_obj_add_val(d, o, "defaults", cv_options_to_json(d, &s->defaults));
    yyjson_mut_obj_add_int(d, o, "maxParallelJobs", s->max_parallel);
    if (s->lo_path) yyjson_mut_obj_add_strcpy(d, o, "libreofficePath", s->lo_path); else yyjson_mut_obj_add_null(d, o, "libreofficePath");
    for (i = 0; i < s->nrules; i++) {
        const watch_rule *r = &s->rules[i]; yyjson_mut_val *ro = yyjson_mut_obj(d), *inc = yyjson_mut_arr(d), *oo = yyjson_mut_obj(d); int k;
        yyjson_mut_obj_add_strcpy(d, ro, "id", r->id);
        yyjson_mut_obj_add_strcpy(d, ro, "name", r->name);
        yyjson_mut_obj_add_bool(d, ro, "enabled", r->enabled != 0);
        yyjson_mut_obj_add_strcpy(d, ro, "folder", r->folder);
        yyjson_mut_obj_add_bool(d, ro, "recursive", r->recursive != 0);
        for (k = 0; k < r->ninclude; k++) yyjson_mut_arr_add_strcpy(d, inc, r->include[k]);
        yyjson_mut_obj_add_val(d, ro, "include", inc);
        yyjson_mut_obj_add_str(d, ro, "target", cv_target_name(r->target));
        if (r->options_json) {
            yyjson_doc *od = yyjson_read(r->options_json, strlen(r->options_json), 0);
            if (od) { yyjson_mut_obj_add_val(d, ro, "options", yyjson_val_mut_copy(d, yyjson_doc_get_root(od))); yyjson_doc_free(od); }
        }
        yyjson_mut_obj_add_str(d, oo, "mode", modes[r->output.mode]);
        if (r->output.folder[0]) yyjson_mut_obj_add_strcpy(d, oo, "folder", r->output.folder); else yyjson_mut_obj_add_null(d, oo, "folder");
        yyjson_mut_obj_add_str(d, oo, "conflict", cf[r->output.conflict]);
        yyjson_mut_obj_add_val(d, ro, "output", oo);
        yyjson_mut_arr_add_val(rules, ro);
    }
    yyjson_mut_obj_add_val(d, o, "watchRules", rules);
    {
        yyjson_doc *ud = yyjson_read(s->ui_json ? s->ui_json : "{}", strlen(s->ui_json ? s->ui_json : "{}"), 0);
        if (ud) { yyjson_mut_obj_add_val(d, o, "ui", yyjson_val_mut_copy(d, yyjson_doc_get_root(ud))); yyjson_doc_free(ud); }
        else yyjson_mut_obj_add_val(d, o, "ui", yyjson_mut_obj(d));
    }
    return o;
}

/* -------------------------------------------------------------- persistence */
static wchar_t *settings_path(void) {
    char *dir = cv_appdata_dir(0); char p[1200]; wchar_t *w;
    if (!dir) return NULL;
    cv_ensure_dir(dir, NULL);
    _snprintf(p, sizeof p - 1, "%s\\settings.json", dir); p[sizeof p - 1] = 0;
    free(dir);
    w = cv_wpath(p);
    return w;
}

static int persist(const settings_t *s) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); char *txt; wchar_t *path, *tmp; size_t len, n; int ok = 0; cv_error e;
    yyjson_mut_doc_set_root(d, settings_to_json(d, s));
    txt = yyjson_mut_write(d, YYJSON_WRITE_PRETTY_TWO_SPACES, &len);
    yyjson_mut_doc_free(d);
    path = settings_path();
    if (!txt || !path) { free(txt); free(path); return 0; }
    n = wcslen(path) + 8; tmp = (wchar_t *)malloc(n * sizeof(wchar_t));
    _snwprintf(tmp, n - 1, L"%ls.tmp", path); tmp[n - 1] = 0;
    if (cv_write_file_w(tmp, txt, len, &e) == CV_OK) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) DeleteFileW(tmp);
    free(txt); free(path); free(tmp);
    return ok;
}

void settings_load(void) {
    wchar_t *path = settings_path(); uint8_t *buf = NULL; size_t n = 0; cv_error e; settings_t s; int have = 0;
    memset(&s, 0, sizeof s);
    lock();
    if (g_loaded) { unlock(); free(path); return; }
    if (path && cv_read_file_w(path, NULL, 4 * 1024 * 1024, &buf, &n, &e) == CV_OK) {
        yyjson_doc *d = yyjson_read((const char *)buf, n, 0);
        if (d && settings_from_json(yyjson_doc_get_root(d), &s, &e) == CV_OK) have = 1;
        yyjson_doc_free(d);
        if (!have) {
            /* corrupt file: keep a copy and start from defaults */
            wchar_t bak[1300]; time_t t = time(NULL);
            _snwprintf(bak, 1299, L"%ls", path);
            { wchar_t *dot = wcsrchr(bak, L'.'); if (dot) *dot = 0; }
            { size_t l = wcslen(bak); _snwprintf(bak + l, 1299 - l, L".corrupt-%lld.json", (long long)t); }
            bak[1299] = 0;
            MoveFileExW(path, bak, MOVEFILE_REPLACE_EXISTING);
        }
        free(buf);
    }
    if (!have) { settings_init_defaults(&s); }
    settings_free(&g_settings);
    g_settings = s;
    g_loaded = 1;
    if (!have) persist(&g_settings);
    unlock();
    free(path);
}

void settings_snapshot(settings_t *out) {
    lock();
    if (!g_loaded) { unlock(); settings_load(); lock(); }
    settings_clone(out, &g_settings);
    unlock();
}

cv_code settings_replace(yyjson_val *root, settings_t *normalized, cv_error *err) {
    settings_t n; cv_code rc = settings_from_json(root, &n, err);
    if (rc != CV_OK) return rc;
    lock();
    settings_free(&g_settings);
    settings_clone(&g_settings, &n);
    persist(&g_settings);
    unlock();
    *normalized = n;
    return CV_OK;
}

void settings_get_lo_path(char *out, size_t cap) {
    lock();
    out[0] = 0;
    if (g_settings.lo_path) { strncpy(out, g_settings.lo_path, cap - 1); out[cap - 1] = 0; }
    unlock();
}
