/* Frameless main window: removes the Windows caption (the UI draws its own title bar with
 * CSS `app-region: drag`, see wv2_host.c) while keeping the resize borders, the DWM shadow,
 * Windows 11 rounded corners, Aero Snap and the system menu. */
#include "app.h"
#include <dwmapi.h>
#include <string.h>

static HWND g_hwnd;
static WNDPROC g_prev_proc;
static int g_last_max = -1;

static int frame_padding(HWND hw) {
    UINT dpi = GetDpiForWindow(hw);
    if (!dpi) dpi = 96;
    return GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

static void emit_state(HWND hw) {
    int max = IsZoomed(hw) ? 1 : 0;
    if (max == g_last_max) return;
    g_last_max = max;
    events_emit("window.changed", max ? "{\"maximized\":true}" : "{\"maximized\":false}");
}

static LRESULT CALLBACK chrome_proc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) {
            /* Let Windows inset the client area by the (invisible on Windows 10/11) resize borders,
             * then give the caption band back to the client area. */
            NCCALCSIZE_PARAMS *p = (NCCALCSIZE_PARAMS *)lp;
            LONG top = p->rgrc[0].top;
            LRESULT r = CallWindowProcW(g_prev_proc, hw, msg, wp, lp);
            if (r != 0) return r;
            p->rgrc[0].top = top;
            /* A maximized window overhangs the monitor by the frame size; keep content on screen. */
            if (IsZoomed(hw)) p->rgrc[0].top += frame_padding(hw);
            return 0;
        }
        break;
    case WM_SIZE:
        emit_state(hw);
        break;
    default:
        break;
    }
    return CallWindowProcW(g_prev_proc, hw, msg, wp, lp);
}

void chrome_install(HWND hw) {
    MARGINS m = {0, 0, 1, 0};   /* 1px DWM frame keeps the drop shadow without a visible caption */
    if (!hw || g_hwnd) return;
    g_hwnd = hw;
    g_prev_proc = (WNDPROC)SetWindowLongPtrW(hw, GWLP_WNDPROC, (LONG_PTR)chrome_proc);
    DwmExtendFrameIntoClientArea(hw, &m);
    /* The first ShowWindow call of a process uses STARTUPINFO's show command instead of its
     * argument. Spend it here (honouring a shortcut's "minimized/maximized" setting) so the
     * title-bar buttons' first ShowWindow call is not silently replaced. */
    ShowWindow(hw, SW_SHOWDEFAULT);
    /* Open maximized, unless the launcher asked for a minimized window. Restoring goes back to
     * the default 1100x760 size set in main.c. */
    if (!IsIconic(hw)) ShowWindow(hw, SW_MAXIMIZE);
    SetWindowPos(hw, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

int chrome_is_maximized(void) { return g_hwnd && IsZoomed(g_hwnd) ? 1 : 0; }

/* Runs on the UI thread (bound callback). Returns 0 on success, -1 for an unknown action. */
int chrome_control(const char *action) {
    if (!g_hwnd || !action) return -1;
    if (!strcmp(action, "state")) { /* query only */ }
    else if (!strcmp(action, "minimize")) ShowWindow(g_hwnd, SW_MINIMIZE);
    else if (!strcmp(action, "toggleMaximize")) ShowWindow(g_hwnd, IsZoomed(g_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
    else if (!strcmp(action, "close")) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    else return -1;
    return 0;
}
