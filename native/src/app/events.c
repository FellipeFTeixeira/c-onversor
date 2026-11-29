/* native -> UI events. Always delivered on the UI thread through webview_dispatch. */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BUFFERED 1000

static webview_t g_w;
static CRITICAL_SECTION g_cs;
static int g_ready, g_stop, g_init;
static char **g_buf; static size_t g_nbuf;

static void dispatch_cb(webview_t w, void *arg) {
    char *js = (char *)arg;
    webview_eval(w, js);
    free(js);
}

static char *make_js(const char *type, const char *data_json) {
    size_t n = strlen(type) + strlen(data_json) + 128; char *s = (char *)malloc(n);
    if (!s) return NULL;
    _snprintf(s, n - 1, "window.__conversor_emit&&window.__conversor_emit({\"type\":\"%s\",\"data\":%s})", type, data_json);
    s[n - 1] = 0;
    return s;
}

void events_init(webview_t w) {
    if (!g_init) { InitializeCriticalSection(&g_cs); g_init = 1; }
    g_w = w;
}

void events_emit(const char *type, const char *data_json) {
    char *js;
    if (!g_init) return;
    js = make_js(type, data_json);
    if (!js) return;
    EnterCriticalSection(&g_cs);
    if (g_stop) { LeaveCriticalSection(&g_cs); free(js); return; }
    if (!g_ready) {
        if (g_nbuf == MAX_BUFFERED) { free(g_buf[0]); memmove(g_buf, g_buf + 1, (MAX_BUFFERED - 1) * sizeof(char *)); g_nbuf--; }
        if (!g_buf) g_buf = (char **)calloc(MAX_BUFFERED, sizeof(char *));
        if (g_buf) g_buf[g_nbuf++] = js; else free(js);
        LeaveCriticalSection(&g_cs);
        return;
    }
    LeaveCriticalSection(&g_cs);
    if (webview_dispatch(g_w, dispatch_cb, js) != WEBVIEW_ERROR_OK) free(js);
}

void events_emit_doc(const char *type, yyjson_mut_doc *doc, yyjson_mut_val *data) {
    char *s;
    yyjson_mut_doc_set_root(doc, data);
    s = cv_json_dup(doc);
    if (s) { events_emit(type, s); free(s); }
}

void events_mark_ready(void) {
    size_t i; char **local = NULL; size_t n = 0;
    if (!g_init) return;
    EnterCriticalSection(&g_cs);
    g_ready = 1;
    local = g_buf; n = g_nbuf; g_buf = NULL; g_nbuf = 0;
    LeaveCriticalSection(&g_cs);
    for (i = 0; i < n; i++) { if (webview_dispatch(g_w, dispatch_cb, local[i]) != WEBVIEW_ERROR_OK) free(local[i]); }
    free(local);
}

void events_shutdown(void) {
    size_t i;
    if (!g_init) return;
    EnterCriticalSection(&g_cs);
    g_stop = 1;
    for (i = 0; i < g_nbuf; i++) free(g_buf[i]);
    free(g_buf); g_buf = NULL; g_nbuf = 0;
    LeaveCriticalSection(&g_cs);
}
