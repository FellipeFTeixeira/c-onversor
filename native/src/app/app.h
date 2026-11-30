/* Shared declarations for the GUI application (c-onversor.exe). */
#ifndef CV_APP_H
#define CV_APP_H

#include "engine.h"
#include "webview/webview.h"

/* ------------------------------------------------------------ settings.c */
typedef struct {
    char id[16];
    char name[128];
    int enabled;
    char folder[1024];
    int recursive;
    char **include; int ninclude;
    cv_target target;
    char *options_json;          /* raw ConvertOptions object or NULL */
    cv_outspec output;
} watch_rule;

typedef struct {
    cv_outspec output;
    cv_options defaults;
    int max_parallel;
    char *lo_path;               /* NULL = auto */
    watch_rule *rules; int nrules;
    char *ui_json;               /* raw JSON object text */
} settings_t;

void settings_init_defaults(settings_t *s);
void settings_free(settings_t *s);
void settings_clone(settings_t *dst, const settings_t *src);
cv_code settings_from_json(yyjson_val *root, settings_t *out, cv_error *err);
yyjson_mut_val *settings_to_json(yyjson_mut_doc *d, const settings_t *s);
/* global store (thread safe) */
void settings_load(void);                         /* reads %APPDATA%, recovers from corruption */
void settings_snapshot(settings_t *out);          /* deep copy of current settings */
cv_code settings_replace(yyjson_val *root, settings_t *normalized, cv_error *err); /* validates, persists, returns copy */
void settings_get_lo_path(char *out, size_t cap);

/* -------------------------------------------------------------- events.c */
void events_init(webview_t w);
void events_emit(const char *type, const char *data_json);  /* thread safe */
void events_emit_doc(const char *type, yyjson_mut_doc *doc, yyjson_mut_val *data);
void events_mark_ready(void);                                /* flush buffered events */
void events_shutdown(void);

/* --------------------------------------------------------------- jobs.c */
typedef struct {
    char **inputs; int n_inputs;
    cv_target target;
    cv_options opts;
} job_request;

void jobs_init(void);
void jobs_shutdown(void);
/* `watch_rule_id` may be NULL. Fills batch_id and job_ids (each at least 16 chars). */
void jobs_submit(const job_request *reqs, int n, const cv_outspec *out, const char *lo_path, const char *watch_rule_id,
                 char *batch_id, char (*job_ids)[16]);
struct cv_pdf_op;
/* pdf.run: single-job batch, takes ownership of `op`. batch_id / job_id need at least 16 chars. */
void jobs_submit_pdf(struct cv_pdf_op *op, const cv_outspec *out, char *batch_id, char *job_id);
int jobs_cancel(const char *batch_id, const char *job_id);
yyjson_mut_val *jobs_active_json(yyjson_mut_doc *d);
void jobs_set_parallel(int n);
int jobs_is_output(const char *path);        /* produced (or reserved) by this process */
void jobs_note_output(const char *path);
void jobs_free_request(job_request *r);

/* ---------------------------------------------------------------- ipc.c */
void ipc_early_init(void);                    /* call before the single-instance server starts */
void ipc_init(webview_t w, int dev_mode);
void ipc_on_call(const char *id, const char *req, void *arg);
/* files received from the command line, a second instance or a drop */
void ipc_files_received(const char *source, const char *drop_id, int pdf_only, cv_inspect_result *r, const cv_error *err);
void ipc_received_paths(const char *source, char **paths, size_t n, int recursive, int pdf_only);   /* async expansion */
void ipc_shutdown(void);

/* ---------------------------------------------------------- shell_menu.c */
int shell_menu_registered(void);
int shell_menu_set(int enabled);              /* returns 0 on success */

/* -------------------------------------------------------------- watch.c */
void watch_restart(const settings_t *s);
void watch_stop(void);
void watch_job_final(const char *rule_id, int ok, const char *input, const char *output, const cv_error *err);
yyjson_mut_val *watch_status_json(yyjson_mut_doc *d);

/* ------------------------------------------------------------ pickers.c */
/* mode: 0 files, 1 folder. filter: "all"|"images"|"documents"|"data"|"text"|"pdf"; multiple: files mode only. Returns UTF-8 path array (malloc). */
int picker_open(HWND owner, int folder, int multiple, const char *filter, const char *initial, const wchar_t *title, char ***paths, size_t *n);
void picker_free(char **paths, size_t n);

/* -------------------------------------------------------- single_instance.c */
typedef void (*si_files_cb)(char **paths, size_t n, void *user);
/* Returns 1 when this process is the primary instance; 0 when files were forwarded to the primary (caller exits). */
int si_start(char **files, size_t nfiles, si_files_cb cb, void *user);
void si_stop(void);

/* ------------------------------------------------------------ wv2_host.c */
typedef struct {
    int debug;
    const char *dev_url;          /* UTF-8 or NULL */
    const char *ui_dir;           /* UTF-8 override or NULL */
    void (*on_drop)(char **paths, size_t n, const char *drop_id, int recursive, int pdf_only);
} wv2_config;
/* Prepares environment variables; call before webview_create. */
void wv2_prepare_env(int debug);
/* Configure WebView2 after creation (before first navigation). Returns 0 on success. */
int wv2_setup(webview_t w, const wv2_config *cfg);
/* Navigate to the UI (virtual host / dev server) or show the error page. */
void wv2_navigate(webview_t w);
void wv2_bring_to_front(webview_t w);
int wv2_ui_found(void);

/* winrt_bridge.cpp: cv_winrt_shutdown + fflush + TerminateProcess (no DLL detach; a GPU driver faults during it). */
void cv_winrt_exit_process(int code);

/* -------------------------------------------------------- window_chrome.c */
/* Removes the native caption (the UI draws its own title bar). Call once, on the UI thread. */
void chrome_install(HWND hw);
int chrome_is_maximized(void);
/* action: "state" (query only) | "minimize" | "toggleMaximize" | "close". Returns 0, or -1 for an unknown action. */
int chrome_control(const char *action);

#endif
