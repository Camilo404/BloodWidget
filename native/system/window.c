#include <windows.h>
#include <dwmapi.h>
#include <wchar.h>
#include "taskbar.h"

#define KEEP_PLACE (SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)
#define BACKDROP_ATTRIBUTE 38
#define BACKDROP_NONE 1
#define RECHECKS 20
#define RECHECK_MS 25
#define LEVEL_DESKTOP 0
#define LEVEL_TASKBAR 2

static DWORD process_of(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid;
}

static HWND own_window(void) {
    static HWND own;
    DWORD self = GetCurrentProcessId();
    if (own && process_of(own) == self) return own;
    own = NULL;
    while ((own = FindWindowExW(NULL, own, L"BloodUiWindowClass", NULL)) && process_of(own) != self) {}
    return own;
}

static HMONITOR monitor_of(HWND w) { return MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST); }

int widget_first_instance(void) {
    HANDLE m = CreateMutexW(NULL, FALSE, L"Local\\BloodWidget.SingleInstance");
    return !(m && GetLastError() == ERROR_ALREADY_EXISTS);
}

static float scale_of(HWND w) { return (float)GetDpiForWindow(w) / 96.0f; }

static BOOL fills_monitor(HWND w, LONG slack) {
    MONITORINFO mi = { .cbSize = sizeof mi };
    RECT r;
    if (!GetMonitorInfoW(monitor_of(w), &mi) || !GetWindowRect(w, &r)) return FALSE;
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top
        && r.right >= mi.rcMonitor.right - slack && r.bottom >= mi.rcMonitor.bottom - slack;
}

static BOOL is_rustyfiles_desktop(HWND w) {
    if (!fills_monitor(w, 1) || IsZoomed(w)) return FALSE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_of(w));
    if (!process) return FALSE;
    wchar_t path[1024] = L"";
    DWORD len = ARRAYSIZE(path);
    BOOL ok = QueryFullProcessImageNameW(process, 0, path, &len);
    CloseHandle(process);
    const wchar_t *name = ok ? wcsrchr(path, L'\\') : NULL;
    return name && !_wcsicmp(name + 1, L"rustyfiles.exe");
}

static BOOL is_desktop(HWND w) {
    wchar_t cls[16] = L"";
    GetClassNameW(w, cls, ARRAYSIZE(cls));
    return !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Progman") || is_rustyfiles_desktop(w);
}

static BOOL is_full_screen(HWND w) {
    if (w == GetShellWindow() || is_desktop(w)) return FALSE;
    if (IsZoomed(w) && (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return FALSE;
    return fills_monitor(w, 0);
}

static BOOL is_above(HWND a, HWND b) {
    while (a && a != b) a = GetWindow(a, GW_HWNDNEXT);
    return a != NULL;
}

int widget_covered(void) {
    static HWND cover;
    HWND own = own_window(), front = GetForegroundWindow();
    if (!own) return 0;
    HMONITOR mon = monitor_of(own);
    if (front && front != cover) {
        if (front == GetShellWindow() || is_desktop(front)) {
            if (cover && !is_above(cover, front)) cover = NULL;
        } else if (monitor_of(front) == mon) {
            cover = front != own && is_full_screen(front) ? front : NULL;
        }
    }
    if (cover && (!IsWindowVisible(cover) || IsIconic(cover) || !is_full_screen(cover)
                  || monitor_of(cover) != mon)) cover = NULL;
    return cover != NULL;
}

static BOOL is_topmost(HWND w) { return (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }

static void place_on_desktop(HWND own) {
    if (is_topmost(own)) SetWindowPos(own, HWND_NOTOPMOST, 0, 0, 0, 0, KEEP_PLACE);
    HWND before = NULL, desktop = GetTopWindow(NULL), last_visible = NULL;
    for (; desktop; desktop = GetWindow(desktop, GW_HWNDNEXT)) {
        if (!IsWindowVisible(desktop)) continue;
        if (is_desktop(desktop)) break;
        last_visible = desktop;
        if (desktop != own) before = desktop;
    }
    if (!desktop || last_visible == own) return;
    HWND after = before && is_topmost(before) == is_topmost(desktop) ? before
               : is_topmost(desktop) ? HWND_TOPMOST : HWND_TOP;
    SetWindowPos(own, after, 0, 0, 0, 0, KEEP_PLACE);
}

static void belong_to(HWND own, HWND owner) {
    static HWND given;
    if (given == owner) return;
    SetWindowLongPtrW(own, GWLP_HWNDPARENT, (LONG_PTR)owner);
    if (GetWindow(own, GW_OWNER) != owner) return;
    given = owner;
    SetWindowPos(own, HWND_TOPMOST, 0, 0, 0, 0, KEEP_PLACE);
}

static BOOL on_desktop;
static int checks_left;

static void CALLBACK recheck(HWND w, UINT msg, UINT_PTR id, DWORD now) {
    (void)w, (void)msg, (void)now;
    HWND own = own_window();
    if (own && on_desktop) place_on_desktop(own);
    if (--checks_left <= 0) KillTimer(NULL, id);
}

static void CALLBACK windows_changed(HWINEVENTHOOK hook, DWORD event, HWND w, LONG object, LONG child, DWORD thread, DWORD time) {
    (void)hook, (void)event, (void)w, (void)object, (void)child, (void)thread, (void)time;
    static UINT_PTR timer;
    if (!on_desktop) return;
    if (checks_left > 0) KillTimer(NULL, timer);
    checks_left = RECHECKS;
    timer = SetTimer(NULL, 0, RECHECK_MS, recheck);
}

void widget_set_level(int level) {
    static BOOL hooked;
    HWND own = own_window();
    if (!own) return;
    if (!hooked) {
        hooked = TRUE;
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, windows_changed, 0, 0, WINEVENT_OUTOFCONTEXT);
        SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, NULL, windows_changed, 0, 0, WINEVENT_OUTOFCONTEXT);
    }
    on_desktop = level == LEVEL_DESKTOP;
    belong_to(own, level == LEVEL_TASKBAR ? taskbar_window() : NULL);
    if (on_desktop) place_on_desktop(own);
    else if (!is_topmost(own)) SetWindowPos(own, HWND_TOPMOST, 0, 0, 0, 0, KEEP_PLACE);
}

double widget_now_ms(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

typedef struct { float x, y; int inside, down; } WidgetPointer;

void widget_pointer(WidgetPointer *out) {
    ZeroMemory(out, sizeof *out);
    HWND own = own_window();
    POINT p;
    RECT r;
    if (!own || !GetCursorPos(&p) || !GetWindowRect(own, &r)) return;
    float scale = scale_of(own);
    out->x = (float)(p.x - r.left) / scale;
    out->y = (float)(p.y - r.top) / scale;
    out->inside = GetAncestor(WindowFromPoint(p), GA_ROOT) == own;
    out->down = GetCapture() == own;
}

typedef struct { float left, top, right, bottom; int free_left, free_top, free_right, free_bottom; float bar_top, bar_bottom, gaps[2 * MOST_GAPS]; } WidgetScreen;

static int nothing_at(LONG x, LONG y) {
    POINT p = { x, y };
    return MonitorFromPoint(p, MONITOR_DEFAULTTONULL) == NULL;
}

void widget_screen(WidgetScreen *out, int with_taskbar) {
    ZeroMemory(out, sizeof *out);
    HWND own = own_window();
    MONITORINFO mi = { .cbSize = sizeof mi };
    if (!own || !GetMonitorInfoW(monitor_of(own), &mi)) return;
    float scale = scale_of(own);
    RECT m = mi.rcMonitor, w = mi.rcWork;
    LONG mx = (m.left + m.right) / 2, my = (m.top + m.bottom) / 2;
    out->left = (float)w.left / scale;
    out->top = (float)w.top / scale;
    out->right = (float)w.right / scale;
    out->bottom = (float)w.bottom / scale;
    out->free_left = w.left == m.left && nothing_at(m.left - 1, my);
    out->free_top = w.top == m.top && nothing_at(mx, m.top - 1);
    out->free_right = w.right == m.right && nothing_at(m.right, my);
    out->free_bottom = w.bottom == m.bottom && nothing_at(mx, m.bottom);
    Taskbar bar;
    if (!with_taskbar || !taskbar_read(monitor_of(own), &bar)) return;
    out->bar_top = (float)bar.at.top / scale;
    out->bar_bottom = (float)bar.at.bottom / scale;
    for (int i = 0; i < bar.count; i++) {
        out->gaps[2 * i] = (float)bar.gaps[i].from / scale;
        out->gaps[2 * i + 1] = (float)bar.gaps[i].to / scale;
    }
}

int widget_shape(float x, float y, float w, float h) {
    static float last[4];
    static BOOL cleared;
    HWND own = own_window();
    if (!own) return 0;
    if (!cleared) {
        int none = BACKDROP_NONE;
        DwmSetWindowAttribute(own, BACKDROP_ATTRIBUTE, &none, sizeof none);
        cleared = TRUE;
    }
    float now[4] = { x, y, w, h };
    if (!memcmp(now, last, sizeof now)) return 1;
    HRGN part = NULL;
    if (w > 0.0f) {
        float scale = scale_of(own);
        part = CreateRectRgn((int)(x * scale), (int)(y * scale), (int)((x + w) * scale + 0.99f), (int)((y + h) * scale + 0.99f));
        if (!part) return 0;
    }
    if (!SetWindowRgn(own, part, FALSE)) {
        if (part) DeleteObject(part);
        return 0;
    }
    memcpy(last, now, sizeof now);
    return 1;
}

int widget_calm(void) {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    return !animate;
}
