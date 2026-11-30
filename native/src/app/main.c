/* c-onversor.exe entry point: command line, single instance, WebView2 window. */
#include "app.h"
#include "cv_winrt.h"
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static webview_t g_w;

static void bring_front_cb(webview_t w, void *arg) { (void)arg; wv2_bring_to_front(w); }

static void on_instance_files(char **paths, size_t n, void *user) {
    (void)user;
    if (n > 0) ipc_received_paths("instance", paths, n, 1, 0);
    if (g_w) webview_dispatch(g_w, bring_front_cb, NULL);
}

static void on_drop(char **paths, size_t n, const char *drop_id, int recursive, int pdf_only) {
    char src[200];
    _snprintf(src, sizeof src - 1, "drop:%s", drop_id ? drop_id : ""); src[sizeof src - 1] = 0;
    ipc_received_paths(src, paths, n, recursive, pdf_only);
}

/* Only http://localhost:<port> and http://127.0.0.1:<port> are accepted as dev URLs. */
static int dev_url_ok(const char *u) {
    const char *p;
    if (!strncmp(u, "http://localhost:", 17)) p = u + 17;
    else if (!strncmp(u, "http://127.0.0.1:", 17)) p = u + 17;
    else return 0;
    if (!(*p >= '0' && *p <= '9')) return 0;
    while (*p >= '0' && *p <= '9') p++;
    return *p == 0 || *p == '/' || *p == '?' || *p == '#';
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmd, int show) {
    int argc = 0, i, debug = 0, reg = 0, unreg = 0, rc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    char **files = NULL; size_t nfiles = 0;
    char *dev_url = NULL, *ui_dir = NULL;
    settings_t st; wv2_config cfg; char init_js[256]; HICON icon;
    (void)hPrev; (void)cmd; (void)show;

    files = (char **)calloc((size_t)argc + 1, sizeof(char *));
    for (i = 1; i < argc; i++) {
        char *u = cv_w_to_utf8(argv[i]);
        if (!u) continue;
        if (!strcmp(u, "--debug")) debug = 1;
        else if (!strcmp(u, "--register-context-menu")) reg = 1;
        else if (!strcmp(u, "--unregister-context-menu")) unreg = 1;
        else if (!strcmp(u, "--files")) { /* marker only */ }
        else if (!strncmp(u, "--dev-url=", 10)) { if (dev_url_ok(u + 10)) dev_url = _strdup(u + 10); }
        else if (!strncmp(u, "--ui-dir=", 9)) ui_dir = _strdup(u + 9);
        else if (u[0] == '-' && u[1] == '-') { /* unknown flag: ignored */ }
        else { char *np = cv_norm_path(u); files[nfiles++] = np ? np : _strdup(u); }
        free(u);
    }
    LocalFree(argv);

    if (reg || unreg) return shell_menu_set(reg ? 1 : 0) == 0 ? 0 : 1;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ipc_early_init();
    if (!si_start(files, nfiles, on_instance_files, NULL)) return 0;   /* forwarded to the running instance */

    cv_purge_tmp();
    settings_load();
    settings_snapshot(&st);
    jobs_init();
    jobs_set_parallel(st.max_parallel);

    wv2_prepare_env(debug);
    g_w = webview_create(debug, NULL);
    if (!g_w) {
        MessageBoxW(NULL, L"Não foi possível iniciar o WebView2. Instale o WebView2 Runtime da Microsoft e tente novamente.", L"C-onversor", MB_OK | MB_ICONERROR);
        settings_free(&st);
        si_stop();
        return 1;
    }
    events_init(g_w);
    ipc_init(g_w, dev_url != NULL);
    webview_bind(g_w, "conversor_ipc", ipc_on_call, NULL);
    _snprintf(init_js, sizeof init_js - 1, "window.__CONVERSOR_NATIVE__={protocol:1,version:\"%s\",devMode:%s};", CV_APP_VERSION, dev_url ? "true" : "false");
    init_js[sizeof init_js - 1] = 0;
    webview_init(g_w, init_js);

    memset(&cfg, 0, sizeof cfg);
    cfg.debug = debug; cfg.dev_url = dev_url; cfg.ui_dir = ui_dir; cfg.on_drop = on_drop;
    if (wv2_setup(g_w, &cfg) != 0) {
        MessageBoxW(NULL, L"Falha ao configurar o WebView2.", L"C-onversor", MB_OK | MB_ICONERROR);
        rc = 1;
    } else {
        HWND hw = (HWND)webview_get_window(g_w);
        webview_set_title(g_w, "C-onversor");
        webview_set_size(g_w, 1100, 760, WEBVIEW_HINT_NONE);
        webview_set_size(g_w, 800, 560, WEBVIEW_HINT_MIN);
        icon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
        if (hw && icon) { SendMessageW(hw, WM_SETICON, ICON_BIG, (LPARAM)icon); SendMessageW(hw, WM_SETICON, ICON_SMALL, (LPARAM)icon); }
        chrome_install(hw);
        if (nfiles > 0) ipc_received_paths("cli", files, nfiles, 1, 0);
        watch_restart(&st);
        wv2_navigate(g_w);
        webview_run(g_w);
    }

    /* shutdown: cancel jobs, kill LibreOffice children, stop watchers, join threads (<= 3 s) */
    events_shutdown();   /* no more UI dispatches: webview_dispatch from worker threads can block once the loop has exited */
    jobs_shutdown();
    cv_winrt_shutdown();   /* drop cached PDF documents once no job can render any more */
    watch_stop();
    si_stop();
    ipc_shutdown();
    webview_destroy(g_w);
    g_w = NULL;
    settings_free(&st);
    cv_winrt_exit_process(rc);   /* never returns: skips DLL detach (Direct2D/GPU driver fault at exit) */
    return rc;
}
