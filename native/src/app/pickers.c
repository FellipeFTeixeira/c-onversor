/* IFileOpenDialog based pickers (C COM bindings). All visible strings are pt-BR. */
#include "app.h"
#include <shobjidl.h>
#include <stdlib.h>
#include <string.h>

void picker_free(char **paths, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) free(paths[i]);
    free(paths);
}

int picker_open(HWND owner, int folder, int multiple, const char *filter, const char *initial, const wchar_t *title, char ***out, size_t *n) {
    IFileOpenDialog *dlg = NULL; HRESULT hr; DWORD opts = 0; int rc = 0;
    static const COMDLG_FILTERSPEC specs[] = {
        {L"Imagens", L"*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.gif;*.tif;*.tiff;*.ico;*.heic;*.heif;*.avif"},
        {L"Documentos", L"*.docx;*.pptx;*.odt;*.ods;*.odp;*.doc;*.xls;*.ppt;*.rtf;*.xlsx"},
        {L"Dados", L"*.csv;*.tsv;*.json;*.yaml;*.yml;*.xlsx"},
        {L"Texto", L"*.txt;*.md;*.log;*.ini;*.xml;*.html;*.htm;*.srt"},
        {L"Documentos PDF", L"*.pdf"},
        {L"Todos os arquivos", L"*.*"}};
    *out = NULL; *n = 0;
    hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg);
    if (FAILED(hr)) return 0;
    IFileOpenDialog_GetOptions(dlg, &opts);
    if (folder) opts |= FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM;
    else opts |= (multiple ? FOS_ALLOWMULTISELECT : 0) | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST;
    IFileOpenDialog_SetOptions(dlg, opts);
    IFileOpenDialog_SetTitle(dlg, title);
    if (!folder) {
        UINT idx = 6; /* "Todos os arquivos" is index 6 (1-based) */
        if (filter && !strcmp(filter, "images")) idx = 1; else if (filter && !strcmp(filter, "documents")) idx = 2;
        else if (filter && !strcmp(filter, "data")) idx = 3; else if (filter && !strcmp(filter, "text")) idx = 4; else if (filter && !strcmp(filter, "pdf")) idx = 5;
        IFileOpenDialog_SetFileTypes(dlg, 6, specs);
        IFileOpenDialog_SetFileTypeIndex(dlg, idx);
    }
    if (initial && *initial) {
        wchar_t *w = cv_utf8_to_w(initial); IShellItem *si = NULL;
        if (w && SUCCEEDED(SHCreateItemFromParsingName(w, NULL, &IID_IShellItem, (void **)&si)) && si) { IFileOpenDialog_SetFolder(dlg, si); IShellItem_Release(si); }
        free(w);
    }
    hr = IFileOpenDialog_Show(dlg, owner);
    if (SUCCEEDED(hr)) {
        IShellItemArray *arr = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResults(dlg, &arr)) && arr) {
            DWORD cnt = 0, i;
            IShellItemArray_GetCount(arr, &cnt);
            *out = (char **)calloc(cnt ? cnt : 1, sizeof(char *));
            for (i = 0; i < cnt; i++) {
                IShellItem *it = NULL; PWSTR p = NULL;
                if (SUCCEEDED(IShellItemArray_GetItemAt(arr, i, &it)) && it) {
                    if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &p)) && p) { (*out)[(*n)++] = cv_w_to_utf8(p); CoTaskMemFree(p); }
                    IShellItem_Release(it);
                }
            }
            IShellItemArray_Release(arr);
            rc = 1;
        }
    }
    IFileOpenDialog_Release(dlg);
    return rc;
}
