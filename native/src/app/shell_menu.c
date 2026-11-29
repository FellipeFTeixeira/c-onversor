/* Explorer context menu (HKCU only) registration, section 7 of the IPC contract. */
#include "app.h"
#include <shlobj.h>
#include <stdio.h>

static const wchar_t *k_keys[] = {L"Software\\Classes\\*\\shell\\C-onversor", L"Software\\Classes\\Directory\\shell\\C-onversor"};

static int exe_path(wchar_t *out, DWORD cap) {
    DWORD n = GetModuleFileNameW(NULL, out, cap);
    return n > 0 && n < cap;
}

static int set_str(HKEY k, const wchar_t *name, const wchar_t *val) {
    return RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

int shell_menu_registered(void) {
    wchar_t exe[1100], want[1300], got[1400];
    int i, ok = 1;
    if (!exe_path(exe, 1100)) return 0;
    _snwprintf(want, 1299, L"\"%ls\" --files \"%%1\"", exe);
    want[1299] = 0;
    for (i = 0; i < 2; i++) {
        wchar_t sub[256];
        DWORD sz = sizeof got - 2;
        LONG r;
        _snwprintf(sub, 255, L"%ls\\command", k_keys[i]);
        sub[255] = 0;
        r = RegGetValueW(HKEY_CURRENT_USER, sub, NULL, RRF_RT_REG_SZ, NULL, got, &sz);
        if (r != ERROR_SUCCESS || _wcsicmp(got, want) != 0) ok = 0;
    }
    return ok;
}

int shell_menu_set(int enabled) {
    int i, rc = 0;
    if (enabled) {
        wchar_t exe[1100], cmd[1300], icon[1200];
        if (!exe_path(exe, 1100)) return 1;
        _snwprintf(cmd, 1299, L"\"%ls\" --files \"%%1\"", exe);
        cmd[1299] = 0;
        _snwprintf(icon, 1199, L"\"%ls\",0", exe);
        icon[1199] = 0;
        for (i = 0; i < 2; i++) {
            HKEY k = NULL, kc = NULL;
            wchar_t sub[256];
            if (RegCreateKeyExW(HKEY_CURRENT_USER, k_keys[i], 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) { rc = 1; continue; }
            if (!set_str(k, L"MUIVerb", L"Converter com C-onversor") || !set_str(k, L"Icon", icon) || !set_str(k, L"MultiSelectModel", L"Player")) rc = 1;
            _snwprintf(sub, 255, L"%ls\\command", k_keys[i]);
            sub[255] = 0;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, sub, 0, NULL, 0, KEY_WRITE, NULL, &kc, NULL) == ERROR_SUCCESS) {
                if (!set_str(kc, NULL, cmd)) rc = 1;
                RegCloseKey(kc);
            } else rc = 1;
            RegCloseKey(k);
        }
    } else {
        for (i = 0; i < 2; i++) {
            LONG r = RegDeleteTreeW(HKEY_CURRENT_USER, k_keys[i]);
            if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) rc = 1;
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return rc;
}
