#include "osdoc.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>

static char *w_to_utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *s = (char *)malloc(n);
    if (!s) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

static wchar_t *utf8_to_w(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

int os_open_pdf_files(void (*on_file)(const char *, void *), void *ud) {
    static wchar_t buf[32768];
    buf[0] = 0;
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"PDF Files\0*.pdf\0All Files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    ofn.lpstrTitle = L"Open PDF in pidi";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST |
                OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return 0;

    int count = 0;
    wchar_t *dir = buf;
    wchar_t *first = buf + wcslen(buf) + 1;
    if (*first == 0) {
        char *u = w_to_utf8(buf);
        if (u) { on_file(u, ud); free(u); count++; }
    } else {
        for (wchar_t *f = first; *f; f += wcslen(f) + 1) {
            wchar_t full[4096];
            swprintf(full, 4096, L"%ls\\%ls", dir, f);
            full[4095] = 0;
            char *u = w_to_utf8(full);
            if (u) { on_file(u, ud); free(u); count++; }
        }
    }
    return count;
}

bool os_save_pdf_file(const char *suggested, char *out, int cap) {
    wchar_t buf[4096]; buf[0] = 0;
    if (suggested && *suggested) {
        wchar_t *w = utf8_to_w(suggested);
        if (w) { wcsncpy(buf, w, 4095); buf[4095] = 0; free(w); }
    }
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"PDF Files\0*.pdf\0All Files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    ofn.lpstrTitle = L"Save PDF as";
    ofn.lpstrDefExt = L"pdf";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&ofn)) return false;
    char *u = w_to_utf8(buf);
    if (!u) return false;
    snprintf(out, cap, "%s", u);
    free(u);
    return true;
}

void os_round_window(void *hwnd, bool rounded) {
    DWORD pref = rounded ? 2 : 1;   // DWMWA_WINDOW_CORNER_PREFERENCE=33; ROUND=2, DONOTROUND=1
    DwmSetWindowAttribute((HWND)hwnd, 33, &pref, sizeof(pref));
}

void os_window_shadow(void *hwnd) {
    MARGINS m = { 1, 1, 1, 1 };
    DwmExtendFrameIntoClientArea((HWND)hwnd, &m);
}

char **os_args_utf8(int argc, char **argv, int *out_count) {
    (void)argc; (void)argv;
    int wc = 0;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wc);
    if (!wargv) { *out_count = 0; return NULL; }
    char **out = (char **)calloc((size_t)wc, sizeof(char *));
    if (!out) { LocalFree(wargv); *out_count = 0; return NULL; }
    for (int i = 0; i < wc; i++) out[i] = w_to_utf8(wargv[i]);
    LocalFree(wargv);
    *out_count = wc;
    return out;
}

void os_focus_window(void *hwnd) {
    HWND h = (HWND)hwnd;
    if (!h) return;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    SetForegroundWindow(h);
    BringWindowToTop(h);
}

bool os_work_area(void *hwnd, int *x, int *y, int *w, int *h) {
    HMONITOR mon = MonitorFromWindow((HWND)hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi; mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(mon, &mi)) return false;
    if (x) *x = mi.rcWork.left;
    if (y) *y = mi.rcWork.top;
    if (w) *w = mi.rcWork.right - mi.rcWork.left;
    if (h) *h = mi.rcWork.bottom - mi.rcWork.top;
    return true;
}

// pidi links -mwindows (GUI subsystem), so the CLI modes borrow the console they
// were launched from. Only streams that aren't already pointed somewhere get
// reopened on CONOUT$ — otherwise `pidi --info x.pdf > out.txt`, or a pipe into
// another tool, would be swallowed by the console.
void os_console_attach(void) {
    HANDLE ho = GetStdHandle(STD_OUTPUT_HANDLE), he = GetStdHandle(STD_ERROR_HANDLE);
    bool out_piped = (ho && ho != INVALID_HANDLE_VALUE && GetFileType(ho) != FILE_TYPE_UNKNOWN);
    bool err_piped = (he && he != INVALID_HANDLE_VALUE && GetFileType(he) != FILE_TYPE_UNKNOWN);
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    if (!out_piped) freopen("CONOUT$", "w", stdout);
    if (!err_piped) freopen("CONOUT$", "w", stderr);
}

void os_open_url(const char *utf8) {
    if (!utf8 || !*utf8) return;
    wchar_t *w = utf8_to_w(utf8);
    if (!w) return;
    ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
}

#else
int  os_open_pdf_files(void (*on_file)(const char *, void *), void *ud) { (void)on_file; (void)ud; return 0; }
bool os_save_pdf_file(const char *suggested, char *out, int cap) { (void)suggested;(void)out;(void)cap; return false; }
void os_round_window(void *hwnd, bool rounded) { (void)hwnd; (void)rounded; }
void os_window_shadow(void *hwnd) { (void)hwnd; }
char **os_args_utf8(int argc, char **argv, int *out_count) { *out_count = argc; return argv; }
void os_focus_window(void *hwnd) { (void)hwnd; }
bool os_work_area(void *hwnd, int *x, int *y, int *w, int *h) { (void)hwnd;(void)x;(void)y;(void)w;(void)h; return false; }
void os_console_attach(void) {}
void os_open_url(const char *utf8) { (void)utf8; }
#endif
