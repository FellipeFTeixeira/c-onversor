/* WebView2 host glue written in C against the C bindings of WebView2.h:
   virtual host mapping, network lockdown, drop handler (postMessageWithAdditionalObjects). */
#include "app.h"
#include "WebView2.h"
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APP_HOST L"c-onversor.example"
#define APP_ORIGIN L"https://c-onversor.example"
#define APP_START "https://c-onversor.example/index.html"

static ICoreWebView2 *g_wv;
static ICoreWebView2Environment *g_env;
static wv2_config g_cfg;
static wchar_t g_dev_origin[128];      /* e.g. http://localhost:5173 */
static wchar_t g_ui_dir[1100];
static int g_ui_found;
static wchar_t g_searched[3][1100];
static int g_nsearched;

typedef struct { const void *lpVtbl; } com_obj;

/* ------------------------------------------------------------------ helpers */
static int has_prefix_i(const wchar_t *s, const wchar_t *p) { return _wcsnicmp(s, p, wcslen(p)) == 0; }

static int origin_matches(const wchar_t *uri, const wchar_t *origin) {
    size_t l = wcslen(origin);
    if (_wcsnicmp(uri, origin, l) != 0) return 0;
    return uri[l] == 0 || uri[l] == L'/' || uri[l] == L'?' || uri[l] == L'#';
}

static int is_app_uri(const wchar_t *uri) {
    if (origin_matches(uri, APP_ORIGIN)) return 1;
    if (g_dev_origin[0]) {
        if (origin_matches(uri, g_dev_origin)) return 1;
        /* websocket for the dev server (HMR) */
        if (has_prefix_i(g_dev_origin, L"http://")) {
            wchar_t ws[160]; _snwprintf(ws, 159, L"ws://%ls", g_dev_origin + 7); ws[159] = 0;
            if (origin_matches(uri, ws)) return 1;
        }
    }
    return 0;
}

static int is_network_scheme(const wchar_t *uri) {
    return has_prefix_i(uri, L"http://") || has_prefix_i(uri, L"https://") || has_prefix_i(uri, L"ws://") || has_prefix_i(uri, L"wss://") ||
           has_prefix_i(uri, L"ftp://");
}

/* top-level navigation allow list: app origin, dev origin, inline error page */
static int nav_allowed(const wchar_t *uri) {
    return is_app_uri(uri) || has_prefix_i(uri, L"data:") || has_prefix_i(uri, L"about:");
}

/* --------------------------------------------------------- common COM glue */
#define DEFINE_HANDLER_BASE(NAME, TYPE, IIDV)                                                                \
    static HRESULT STDMETHODCALLTYPE NAME##_QI(TYPE *This, REFIID riid, void **ppv) {                       \
        if (!ppv) return E_POINTER;                                                                          \
        if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &(IIDV))) { *ppv = This; return S_OK; }      \
        *ppv = NULL; return E_NOINTERFACE;                                                                   \
    }                                                                                                        \
    static ULONG STDMETHODCALLTYPE NAME##_AddRef(TYPE *This) { (void)This; return 2; }                      \
    static ULONG STDMETHODCALLTYPE NAME##_Release(TYPE *This) { (void)This; return 1; }

/* ------------------------------------------------- NavigationStarting handler */
DEFINE_HANDLER_BASE(nav, ICoreWebView2NavigationStartingEventHandler, IID_ICoreWebView2NavigationStartingEventHandler)
static HRESULT STDMETHODCALLTYPE nav_Invoke(ICoreWebView2NavigationStartingEventHandler *This, ICoreWebView2 *sender, ICoreWebView2NavigationStartingEventArgs *args) {
    LPWSTR uri = NULL; (void)This; (void)sender;
    if (SUCCEEDED(ICoreWebView2NavigationStartingEventArgs_get_Uri(args, &uri)) && uri) {
        if (!nav_allowed(uri)) ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
        CoTaskMemFree(uri);
    }
    return S_OK;
}
static ICoreWebView2NavigationStartingEventHandlerVtbl vt_nav = {nav_QI, nav_AddRef, nav_Release, nav_Invoke};
static com_obj h_nav = {&vt_nav};

/* ------------------------------------------------- NewWindowRequested handler */
DEFINE_HANDLER_BASE(newwin, ICoreWebView2NewWindowRequestedEventHandler, IID_ICoreWebView2NewWindowRequestedEventHandler)
static HRESULT STDMETHODCALLTYPE newwin_Invoke(ICoreWebView2NewWindowRequestedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2NewWindowRequestedEventArgs *args) {
    (void)This; (void)sender;
    ICoreWebView2NewWindowRequestedEventArgs_put_Handled(args, TRUE);   /* denied: no new windows */
    return S_OK;
}
static ICoreWebView2NewWindowRequestedEventHandlerVtbl vt_newwin = {newwin_QI, newwin_AddRef, newwin_Release, newwin_Invoke};
static com_obj h_newwin = {&vt_newwin};

/* ------------------------------------------------ WebResourceRequested handler */
DEFINE_HANDLER_BASE(res, ICoreWebView2WebResourceRequestedEventHandler, IID_ICoreWebView2WebResourceRequestedEventHandler)
static HRESULT STDMETHODCALLTYPE res_Invoke(ICoreWebView2WebResourceRequestedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2WebResourceRequestedEventArgs *args) {
    ICoreWebView2WebResourceRequest *rq = NULL; LPWSTR uri = NULL; (void)This; (void)sender;
    if (SUCCEEDED(ICoreWebView2WebResourceRequestedEventArgs_get_Request(args, &rq)) && rq) {
        if (SUCCEEDED(ICoreWebView2WebResourceRequest_get_Uri(rq, &uri)) && uri) {
            if (is_network_scheme(uri) && !is_app_uri(uri) && g_env) {
                ICoreWebView2WebResourceResponse *resp = NULL;
                if (SUCCEEDED(ICoreWebView2Environment_CreateWebResourceResponse(g_env, NULL, 403, L"Forbidden", L"", &resp)) && resp) {
                    ICoreWebView2WebResourceRequestedEventArgs_put_Response(args, resp);
                    ICoreWebView2WebResourceResponse_Release(resp);
                }
            }
            CoTaskMemFree(uri);
        }
        ICoreWebView2WebResourceRequest_Release(rq);
    }
    return S_OK;
}
static ICoreWebView2WebResourceRequestedEventHandlerVtbl vt_res = {res_QI, res_AddRef, res_Release, res_Invoke};
static com_obj h_res = {&vt_res};

/* ----------------------------------------------- WebMessageReceived (file drop) */
DEFINE_HANDLER_BASE(msg, ICoreWebView2WebMessageReceivedEventHandler, IID_ICoreWebView2WebMessageReceivedEventHandler)
static HRESULT STDMETHODCALLTYPE msg_Invoke(ICoreWebView2WebMessageReceivedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2WebMessageReceivedEventArgs *args) {
    LPWSTR src = NULL, text = NULL; char *u8 = NULL; yyjson_doc *doc = NULL; yyjson_val *root, *m, *id, *rec, *pur; int pdf_only = 0;
    ICoreWebView2WebMessageReceivedEventArgs2 *args2 = NULL; ICoreWebView2ObjectCollectionView *coll = NULL;
    char **paths = NULL; size_t n = 0; UINT count = 0, i; (void)This; (void)sender;
    if (FAILED(ICoreWebView2WebMessageReceivedEventArgs_get_Source(args, &src)) || !src) return S_OK;
    if (!is_app_uri(src)) { CoTaskMemFree(src); return S_OK; }         /* only our own origin may post drops */
    CoTaskMemFree(src);
    if (FAILED(ICoreWebView2WebMessageReceivedEventArgs_TryGetWebMessageAsString(args, &text)) || !text) return S_OK;
    if (wcslen(text) > 4096) { CoTaskMemFree(text); return S_OK; }
    u8 = cv_w_to_utf8(text);
    CoTaskMemFree(text);
    if (!u8) return S_OK;
    doc = yyjson_read(u8, strlen(u8), 0);
    free(u8);
    root = doc ? yyjson_doc_get_root(doc) : NULL;
    m = root && yyjson_is_obj(root) ? yyjson_obj_get(root, "conversor") : NULL;
    if (!m || !yyjson_is_str(m) || strcmp(yyjson_get_str(m), "drop")) { yyjson_doc_free(doc); return S_OK; }
    id = yyjson_obj_get(root, "dropId"); rec = yyjson_obj_get(root, "recursive"); pur = yyjson_obj_get(root, "purpose");
    if (pur && yyjson_is_str(pur) && !strcmp(yyjson_get_str(pur), "pdf")) pdf_only = 1;
    if (SUCCEEDED(ICoreWebView2WebMessageReceivedEventArgs_QueryInterface(args, &IID_ICoreWebView2WebMessageReceivedEventArgs2, (void **)&args2)) && args2) {
        if (SUCCEEDED(ICoreWebView2WebMessageReceivedEventArgs2_get_AdditionalObjects(args2, &coll)) && coll) {
            ICoreWebView2ObjectCollectionView_get_Count(coll, &count);
            if (count > CV_MAX_FILES) count = CV_MAX_FILES;
            paths = (char **)calloc(count ? count : 1, sizeof(char *));
            for (i = 0; i < count; i++) {
                IUnknown *unk = NULL;
                if (SUCCEEDED(ICoreWebView2ObjectCollectionView_GetValueAtIndex(coll, i, &unk)) && unk) {
                    ICoreWebView2File *f = NULL;
                    if (SUCCEEDED(IUnknown_QueryInterface(unk, &IID_ICoreWebView2File, (void **)&f)) && f) {
                        LPWSTR p = NULL;
                        if (SUCCEEDED(ICoreWebView2File_get_Path(f, &p)) && p) { paths[n] = cv_w_to_utf8(p); if (paths[n]) n++; CoTaskMemFree(p); }
                        ICoreWebView2File_Release(f);
                    }
                    IUnknown_Release(unk);
                }
            }
            ICoreWebView2ObjectCollectionView_Release(coll);
        }
        ICoreWebView2WebMessageReceivedEventArgs2_Release(args2);
    }
    if (g_cfg.on_drop) g_cfg.on_drop(paths, n, id && yyjson_is_str(id) && strlen(yyjson_get_str(id)) < 128 ? yyjson_get_str(id) : "", rec && yyjson_is_bool(rec) ? yyjson_get_bool(rec) : 1, pdf_only);
    { size_t k; for (k = 0; k < n; k++) free(paths[k]); free(paths); }
    yyjson_doc_free(doc);
    return S_OK;
}
static ICoreWebView2WebMessageReceivedEventHandlerVtbl vt_msg = {msg_QI, msg_AddRef, msg_Release, msg_Invoke};
static com_obj h_msg = {&vt_msg};

/* --------------------------------------------------------------- public API */
void wv2_prepare_env(int debug) {
    char *base = cv_appdata_dir(1); wchar_t *w, path[1200];
    if (!base) return;
    { char p[1200]; _snprintf(p, sizeof p - 1, "%s\\WebView2", base); p[sizeof p - 1] = 0; cv_ensure_dir(p, NULL); w = cv_utf8_to_w(p); }
    if (w) { _snwprintf(path, 1199, L"%ls", w); path[1199] = 0; SetEnvironmentVariableW(L"WEBVIEW2_USER_DATA_FOLDER", path); free(w); }
    {
        wchar_t args[1024]; wchar_t extra[512];
        DWORD n = debug ? GetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", extra, 512) : 0;   /* debug only: lets tests attach devtools */
        _snwprintf(args, 1023, L"--disable-background-networking --disable-component-update --no-pings --disable-domain-reliability%ls%ls",
                   (n > 0 && n < 512) ? L" " : L"", (n > 0 && n < 512) ? extra : L"");
        args[1023] = 0;
        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", args);
    }
    free(base);
}

static int has_index(const wchar_t *dir) {
    wchar_t p[1300]; _snwprintf(p, 1299, L"%ls\\index.html", dir); p[1299] = 0;
    { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
}

static void resolve_ui_dir(const char *override_dir) {
    wchar_t exe[1100], exedir[1100], cand[1300]; wchar_t *slash;
    g_ui_found = 0; g_nsearched = 0;
    GetModuleFileNameW(NULL, exe, 1100);
    wcscpy(exedir, exe);
    slash = wcsrchr(exedir, L'\\'); if (slash) *slash = 0;
    if (override_dir && *override_dir) {
        wchar_t *w = cv_utf8_to_w(override_dir);
        if (w) { wchar_t full[1300]; GetFullPathNameW(w, 1300, full, NULL); free(w); wcsncpy(g_searched[g_nsearched], full, 1099); g_nsearched++; if (has_index(full)) { wcsncpy(g_ui_dir, full, 1099); g_ui_found = 1; return; } }
    }
    _snwprintf(cand, 1299, L"%ls\\ui", exedir); cand[1299] = 0;
    wcsncpy(g_searched[g_nsearched], cand, 1099); g_nsearched++;
    if (has_index(cand)) { wcsncpy(g_ui_dir, cand, 1099); g_ui_found = 1; return; }
    _snwprintf(cand, 1299, L"%ls\\..\\..\\..\\ui\\dist", exedir); cand[1299] = 0;
    { wchar_t full[1300]; if (GetFullPathNameW(cand, 1300, full, NULL)) { wcsncpy(g_searched[g_nsearched], full, 1099); g_nsearched++; if (has_index(full)) { wcsncpy(g_ui_dir, full, 1099); g_ui_found = 1; return; } } }
}

int wv2_ui_found(void) { return g_ui_found; }

int wv2_setup(webview_t w, const wv2_config *cfg) {
    ICoreWebView2Controller *ctl = (ICoreWebView2Controller *)webview_get_native_handle(w, WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER);
    ICoreWebView2 *wv = NULL; EventRegistrationToken tok; ICoreWebView2Settings *st = NULL; int debug;
    g_cfg = *cfg; debug = cfg->debug;
    if (cfg->dev_url) {
        /* origin = scheme://host:port of the dev url */
        wchar_t *wu = cv_utf8_to_w(cfg->dev_url);
        if (wu) {
            const wchar_t *p = wcsstr(wu, L"://"); size_t l = 0;
            if (p) { p += 3; l = (size_t)(p - wu); while (wu[l] && wu[l] != L'/' && wu[l] != L'?' && wu[l] != L'#') l++; }
            if (l && l < 120) { wcsncpy(g_dev_origin, wu, l); g_dev_origin[l] = 0; }
            free(wu);
        }
    }
    resolve_ui_dir(cfg->ui_dir);
    if (!ctl) return 1;
    if (FAILED(ICoreWebView2Controller_get_CoreWebView2(ctl, &wv)) || !wv) return 2;
    g_wv = wv;
    {
        ICoreWebView2_2 *wv2 = NULL;
        if (SUCCEEDED(ICoreWebView2_QueryInterface(wv, &IID_ICoreWebView2_2, (void **)&wv2)) && wv2) {
            ICoreWebView2_2_get_Environment(wv2, &g_env);
            ICoreWebView2_2_Release(wv2);
        }
    }
    if (SUCCEEDED(ICoreWebView2_get_Settings(wv, &st)) && st) {
        void *x = NULL;
        ICoreWebView2Settings_put_AreDefaultContextMenusEnabled(st, debug ? TRUE : FALSE);
        ICoreWebView2Settings_put_IsStatusBarEnabled(st, FALSE);
        ICoreWebView2Settings_put_AreDevToolsEnabled(st, debug ? TRUE : FALSE);
        if (SUCCEEDED(ICoreWebView2Settings_QueryInterface(st, &IID_ICoreWebView2Settings3, &x)) && x) { ICoreWebView2Settings3_put_AreBrowserAcceleratorKeysEnabled((ICoreWebView2Settings3 *)x, debug ? TRUE : FALSE); ICoreWebView2Settings3_Release((ICoreWebView2Settings3 *)x); }
        x = NULL;
        if (SUCCEEDED(ICoreWebView2Settings_QueryInterface(st, &IID_ICoreWebView2Settings4, &x)) && x) { ICoreWebView2Settings4_put_IsGeneralAutofillEnabled((ICoreWebView2Settings4 *)x, FALSE); ICoreWebView2Settings4_put_IsPasswordAutosaveEnabled((ICoreWebView2Settings4 *)x, FALSE); ICoreWebView2Settings4_Release((ICoreWebView2Settings4 *)x); }
        x = NULL;
        if (SUCCEEDED(ICoreWebView2Settings_QueryInterface(st, &IID_ICoreWebView2Settings5, &x)) && x) { ICoreWebView2Settings5_put_IsPinchZoomEnabled((ICoreWebView2Settings5 *)x, debug ? TRUE : FALSE); ICoreWebView2Settings5_Release((ICoreWebView2Settings5 *)x); }
        ICoreWebView2Settings_put_IsZoomControlEnabled(st, debug ? TRUE : FALSE);
        x = NULL;
        if (SUCCEEDED(ICoreWebView2Settings_QueryInterface(st, &IID_ICoreWebView2Settings8, &x)) && x) { ICoreWebView2Settings8_put_IsReputationCheckingRequired((ICoreWebView2Settings8 *)x, FALSE); ICoreWebView2Settings8_Release((ICoreWebView2Settings8 *)x); }
        x = NULL;
        /* Frameless window: the UI title bar uses CSS `app-region: drag` (drag, double-click maximize, system menu). */
        if (SUCCEEDED(ICoreWebView2Settings_QueryInterface(st, &IID_ICoreWebView2Settings9, &x)) && x) { ICoreWebView2Settings9_put_IsNonClientRegionSupportEnabled((ICoreWebView2Settings9 *)x, TRUE); ICoreWebView2Settings9_Release((ICoreWebView2Settings9 *)x); }
        ICoreWebView2Settings_Release(st);
    }
    ICoreWebView2_add_NavigationStarting(wv, (ICoreWebView2NavigationStartingEventHandler *)&h_nav, &tok);
    ICoreWebView2_add_NewWindowRequested(wv, (ICoreWebView2NewWindowRequestedEventHandler *)&h_newwin, &tok);
    ICoreWebView2_AddWebResourceRequestedFilter(wv, L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    ICoreWebView2_add_WebResourceRequested(wv, (ICoreWebView2WebResourceRequestedEventHandler *)&h_res, &tok);
    ICoreWebView2_add_WebMessageReceived(wv, (ICoreWebView2WebMessageReceivedEventHandler *)&h_msg, &tok);
    if (!cfg->dev_url && g_ui_found) {
        ICoreWebView2_3 *wv3 = NULL;
        if (SUCCEEDED(ICoreWebView2_QueryInterface(wv, &IID_ICoreWebView2_3, (void **)&wv3)) && wv3) {
            ICoreWebView2_3_SetVirtualHostNameToFolderMapping(wv3, APP_HOST, g_ui_dir, COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
            ICoreWebView2_3_Release(wv3);
        } else g_ui_found = 0;
    }
    return 0;
}

static void html_escape(const wchar_t *in, char *out, size_t cap) {
    char *u = cv_w_to_utf8(in); size_t o = 0, i;
    if (!u) { out[0] = 0; return; }
    for (i = 0; u[i] && o + 8 < cap; i++) {
        if (u[i] == '<') { memcpy(out + o, "&lt;", 4); o += 4; }
        else if (u[i] == '>') { memcpy(out + o, "&gt;", 4); o += 4; }
        else if (u[i] == '&') { memcpy(out + o, "&amp;", 5); o += 5; }
        else if (u[i] == '"') { memcpy(out + o, "&quot;", 6); o += 6; }
        else out[o++] = u[i];
    }
    out[o] = 0; free(u);
}

void wv2_navigate(webview_t w) {
    if (g_cfg.dev_url) { webview_navigate(w, g_cfg.dev_url); return; }
    if (g_ui_found) { webview_navigate(w, APP_START); return; }
    {
        char html[8192]; char esc[3][1300]; int i; size_t o;
        for (i = 0; i < 3; i++) { esc[i][0] = 0; if (i < g_nsearched) html_escape(g_searched[i], esc[i], sizeof esc[i]); }
        o = (size_t)_snprintf(html, sizeof html - 1,
            "<!doctype html><html lang=\"pt-BR\"><head><meta charset=\"utf-8\"><title>C-onversor</title>"
            "<style>body{font-family:'Segoe UI',sans-serif;background:#111;color:#eee;display:flex;align-items:center;justify-content:center;height:100vh;margin:0}"
            "main{max-width:640px;padding:32px}h1{font-size:22px;margin:0 0 12px}code{background:#222;padding:2px 6px;border-radius:4px;word-break:break-all}"
            "li{margin:6px 0}</style></head><body><main><h1>UI n&atilde;o encontrada</h1>"
            "<p>A interface do C-onversor n&atilde;o foi encontrada. Reinstale o aplicativo ou gere a interface com <code>npm run build</code> na pasta <code>ui</code>.</p>"
            "<p>Locais verificados:</p><ul>");
        for (i = 0; i < g_nsearched && o < sizeof html - 1500; i++) o += (size_t)_snprintf(html + o, sizeof html - o - 1, "<li><code>%s</code></li>", esc[i]);
        _snprintf(html + o, sizeof html - o - 1, "</ul></main></body></html>");
        html[sizeof html - 1] = 0;
        webview_set_html(w, html);
    }
}

void wv2_bring_to_front(webview_t w) {
    HWND h = (HWND)webview_get_window(w);
    if (!h) return;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    SetForegroundWindow(h);
}
