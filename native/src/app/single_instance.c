/* Single instance (mutex + per-user named pipe) with multi-select forwarding and 400 ms debounce. */
#include "app.h"
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MSG_MAX 65536
#define CHUNK_MAX 60000

static HANDLE g_mutex, g_pipe, g_thread, g_stop;
static wchar_t g_pipe_name[256];
static si_files_cb g_cb;
static void *g_user;
static char **g_pend;
static size_t g_npend, g_cappend;
static DWORD g_last;

static int build_pipe_name(void) {
    HANDLE tok = NULL; BYTE buf[256]; DWORD n = 0; LPWSTR sid = NULL; int ok = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return 0;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof buf, &n) && ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &sid)) {
        _snwprintf(g_pipe_name, 255, L"\\\\.\\pipe\\C-onversor.v1.%ls", sid);
        g_pipe_name[255] = 0;
        LocalFree(sid);
        ok = 1;
    }
    CloseHandle(tok);
    return ok;
}

static void pend_add(const char *p) {
    if (g_npend == g_cappend) {
        size_t nc = g_cappend ? g_cappend * 2 : 16;
        char **np = (char **)realloc(g_pend, nc * sizeof(char *));
        if (!np) return;
        g_pend = np;
        g_cappend = nc;
    }
    g_pend[g_npend++] = _strdup(p);
}

/* Parses one message; returns the number of files it carried. */
static size_t handle_message(const char *msg, size_t len) {
    yyjson_doc *d = yyjson_read(msg, len, 0);
    yyjson_val *root = d ? yyjson_doc_get_root(d) : NULL, *files, *f;
    size_t i, max, count = 0;
    if (!root || !yyjson_is_obj(root)) { yyjson_doc_free(d); return 0; }
    files = yyjson_obj_get(root, "files");
    if (files && yyjson_is_arr(files) && yyjson_arr_size(files) <= 10000) {
        yyjson_arr_foreach(files, i, max, f) {
            if (yyjson_is_str(f) && *yyjson_get_str(f) && strlen(yyjson_get_str(f)) < 4096) { pend_add(yyjson_get_str(f)); count++; }
        }
    }
    g_last = GetTickCount();
    yyjson_doc_free(d);
    return count;
}

static void flush_pending(void) {
    char **p = g_pend;
    size_t n = g_npend, i;
    g_pend = NULL;
    g_npend = 0;
    g_cappend = 0;
    if (g_cb && n > 0) g_cb(p, n, g_user);
    for (i = 0; i < n; i++) free(p[i]);
    free(p);
}

static HANDLE make_pipe(int first) {
    return CreateNamedPipeW(g_pipe_name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES,
                            MSG_MAX, MSG_MAX, 0, NULL);
}

static void write_reply(HANDLE ev, const char *data, DWORD len) {
    OVERLAPPED ov2;
    DWORD wrote = 0;
    memset(&ov2, 0, sizeof ov2);
    ov2.hEvent = ev;
    ResetEvent(ev);
    if (!WriteFile(g_pipe, data, len, &wrote, &ov2) && GetLastError() == ERROR_IO_PENDING) {
        WaitForSingleObject(ev, 1000);
        GetOverlappedResult(g_pipe, &ov2, &wrote, FALSE);
    }
    FlushFileBuffers(g_pipe);
}

static DWORD WINAPI server_thread(LPVOID p) {
    OVERLAPPED ov;
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    char *buf = (char *)malloc(MSG_MAX + 1);
    (void)p;
    memset(&ov, 0, sizeof ov);
    ov.hEvent = ev;
    while (WaitForSingleObject(g_stop, 0) != WAIT_OBJECT_0) {
        BOOL conn;
        DWORD err, got = 0, w;
        HANDLE waits[2];
        ResetEvent(ev);
        conn = ConnectNamedPipe(g_pipe, &ov);
        err = conn ? 0 : GetLastError();
        if (!conn && err == ERROR_PIPE_CONNECTED) {
            /* client connected before we called */
        } else if (!conn && err == ERROR_IO_PENDING) {
            for (;;) {
                waits[0] = ev;
                waits[1] = g_stop;
                w = WaitForMultipleObjects(2, waits, FALSE, 100);
                if (w == WAIT_OBJECT_0) break;
                if (w == WAIT_OBJECT_0 + 1) { CancelIo(g_pipe); goto out; }
                if (g_npend > 0 && GetTickCount() - g_last >= 400) flush_pending();
            }
        } else {
            Sleep(50);
            continue;
        }
        {
            ULONG csid = 0;
            DWORD mysid = 0;
            ProcessIdToSessionId(GetCurrentProcessId(), &mysid);
            if (GetNamedPipeClientSessionId(g_pipe, &csid) && csid != mysid) { DisconnectNamedPipe(g_pipe); continue; }
        }
        ResetEvent(ev);
        {
            BOOL ok = ReadFile(g_pipe, buf, MSG_MAX, &got, &ov);
            err = ok ? 0 : GetLastError();
            if (!ok && err == ERROR_IO_PENDING) {
                w = WaitForSingleObject(ev, 2000);
                if (w != WAIT_OBJECT_0) { CancelIo(g_pipe); DisconnectNamedPipe(g_pipe); continue; }
                ok = GetOverlappedResult(g_pipe, &ov, &got, FALSE);
                err = ok ? 0 : GetLastError();
            }
            if (ok && got > 0) {
                size_t nfiles;
                buf[got] = 0;
                nfiles = handle_message(buf, got);
                write_reply(ev, "{\"ok\":true}", 11);
                if (nfiles == 0 && g_cb) g_cb(NULL, 0, g_user); /* bare activation: just focus the window */
            } else if (err == ERROR_MORE_DATA) {
                write_reply(ev, "{\"ok\":false}", 12);
            }
        }
        DisconnectNamedPipe(g_pipe);
    }
out:
    if (g_npend > 0) flush_pending();
    free(buf);
    CloseHandle(ev);
    return 0;
}

static int forward(char **files, size_t n) {
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD t0 = GetTickCount(), mode = PIPE_READMODE_MESSAGE;
    size_t i = 0;
    int sent_any = 0;
    while (GetTickCount() - t0 < 10000) {
        h = CreateFileW(g_pipe_name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) break;
        if (GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeW(g_pipe_name, 500); else Sleep(200);
    }
    if (h == INVALID_HANDLE_VALUE) return 0;
    SetNamedPipeHandleState(h, &mode, NULL, NULL);
    {
        ULONG pid = 0;
        if (GetNamedPipeServerProcessId(h, &pid)) AllowSetForegroundWindow(pid);
    }
    do {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *o = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d);
        size_t used = 40;
        char *s, ack[64];
        DWORD wrote = 0, got = 0;
        yyjson_mut_obj_add_int(d, o, "v", 1);
        while (i < n) {
            char *abs = cv_norm_path(files[i]);
            size_t l = (abs ? strlen(abs) : 0) * 2 + 8;
            if (!abs) { i++; continue; }
            if (used + l > CHUNK_MAX && used > 40) { free(abs); break; }
            yyjson_mut_arr_add_strcpy(d, arr, abs);
            used += l;
            i++;
            free(abs);
        }
        yyjson_mut_obj_add_val(d, o, "files", arr);
        yyjson_mut_doc_set_root(d, o);
        s = cv_json_dup(d);
        yyjson_mut_doc_free(d);
        if (!s) break;
        if (!WriteFile(h, s, (DWORD)strlen(s), &wrote, NULL)) { free(s); break; }
        free(s);
        if (!ReadFile(h, ack, sizeof ack - 1, &got, NULL)) break;
        sent_any = 1;
    } while (i < n);
    CloseHandle(h);
    return sent_any;
}

int si_start(char **files, size_t nfiles, si_files_cb cb, void *user) {
    DWORD err;
    g_cb = cb;
    g_user = user;
    if (!build_pipe_name()) return 1;
    g_mutex = CreateMutexW(NULL, FALSE, L"Local\\C-onversor.v1.SingleInstance");
    err = GetLastError();
    if (g_mutex && err != ERROR_ALREADY_EXISTS) {
        g_pipe = make_pipe(1);
    } else {
        if (forward(files, nfiles)) return 0;
        g_pipe = make_pipe(1); /* nobody answered: take over */
    }
    if (g_pipe == INVALID_HANDLE_VALUE) { g_pipe = NULL; return 1; }
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, server_thread, NULL, 0, NULL);
    return 1;
}

void si_stop(void) {
    if (g_stop) SetEvent(g_stop);
    if (g_thread) { WaitForSingleObject(g_thread, 2000); CloseHandle(g_thread); g_thread = NULL; }
    if (g_pipe) { CloseHandle(g_pipe); g_pipe = NULL; }
    if (g_stop) { CloseHandle(g_stop); g_stop = NULL; }
    if (g_mutex) { CloseHandle(g_mutex); g_mutex = NULL; }
}
