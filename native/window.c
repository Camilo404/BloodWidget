/* The widget's window: where it is, what covers it, and which part of it takes the pointer. */
#include <windows.h>
#include <dwmapi.h>
#include <wchar.h>

/* The widget's own window. */
static HWND own_window(void) {
    HWND w = NULL;
    while ((w = FindWindowExW(NULL, w, L"BloodUiWindowClass", NULL))) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == GetCurrentProcessId()) return w;
    }
    return NULL;
}

/* 1 for the first copy in this session, 0 for any later one. The mutex lives as long as the process. */
int widget_first_instance(void) {
    HANDLE m = CreateMutexW(NULL, FALSE, L"Local\\BloodWidget.SingleInstance");
    return !(m && GetLastError() == ERROR_ALREADY_EXISTS);
}

/* Pixels per point on the monitor of `w`. */
static float scale_of(HWND w) { return (float)GetDpiForWindow(w) / 96.0f; }

/* Whether `w` covers its whole monitor, but for `slack` pixels at the right and bottom. */
static BOOL fills_monitor(HWND w, LONG slack) {
    MONITORINFO mi = { .cbSize = sizeof mi };
    RECT r;
    if (!GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi) || !GetWindowRect(w, &r)) return FALSE;
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top
        && r.right >= mi.rcMonitor.right - slack && r.bottom >= mi.rcMonitor.bottom - slack;
}

/* rustyfiles draws its own desktop: a window over the whole monitor, on top of the Windows one.
   Its ordinary file windows are smaller, or have a caption when maximized. */
static BOOL is_rustyfiles_desktop(HWND w) {
    if (!fills_monitor(w, 1) || IsZoomed(w)) return FALSE;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return FALSE;
    wchar_t path[1024] = L"";
    DWORD len = 1024;
    BOOL ok = QueryFullProcessImageNameW(process, 0, path, &len);
    CloseHandle(process);
    const wchar_t *name = ok ? wcsrchr(path, L'\\') : NULL;
    return name && !_wcsicmp(name + 1, L"rustyfiles.exe");
}

static BOOL is_desktop(HWND w) {
    wchar_t cls[16] = L"";
    GetClassNameW(w, cls, 16);
    return !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Progman") || is_rustyfiles_desktop(w);
}

/* Whether `w` is a full-screen app, not the desktop or an ordinary maximized window. */
static BOOL is_full_screen(HWND w) {
    if (w == GetShellWindow() || is_desktop(w)) return FALSE;
    /* A maximized window covers the screen too when the taskbar hides itself, but keeps its caption. */
    if (IsZoomed(w) && (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return FALSE;
    return fills_monitor(w, 0);
}

static BOOL is_above(HWND a, HWND b) {
    while (a && a != b) a = GetWindow(a, GW_HWNDNEXT);
    return a != NULL;
}

/* 1 while a full-screen app covers the widget's monitor. It keeps counting after the focus moves to
   another monitor, until it closes, shrinks, or something else on its own monitor takes the focus. */
int widget_covered(void) {
    static HWND cover;
    HWND own = own_window(), front = GetForegroundWindow();
    if (!own) return 0;
    HMONITOR mon = MonitorFromWindow(own, MONITOR_DEFAULTTONEAREST);
    if (front && front != cover) {
        /* The desktop spans every monitor: it only uncovers this one when raised above the app. */
        if (front == GetShellWindow() || is_desktop(front)) {
            if (cover && !is_above(cover, front)) cover = NULL;
        } else if (MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST) == mon) {
            cover = front != own && is_full_screen(front) ? front : NULL;
        }
    }
    if (cover && (!IsWindowVisible(cover) || IsIconic(cover) || !is_full_screen(cover)
                  || MonitorFromWindow(cover, MONITOR_DEFAULTTONEAREST) != mon)) cover = NULL;
    return cover != NULL;
}

static BOOL is_topmost(HWND w) { return (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }

/* Puts the widget right above the desktop. HWND_BOTTOM is not enough: "Show desktop" raises the
   desktop windows, and the bottom is then behind them. */
static void place_on_desktop(HWND own) {
    if (is_topmost(own)) SetWindowPos(own, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    HWND before = NULL, desktop = GetTopWindow(NULL), last_visible = NULL;
    for (; desktop; desktop = GetWindow(desktop, GW_HWNDNEXT)) {
        if (!IsWindowVisible(desktop)) continue;
        if (is_desktop(desktop)) break;
        last_visible = desktop;
        if (desktop != own) before = desktop;
    }
    if (!desktop || last_visible == own) return; /* no desktop, or already in place */
    HWND after = before && is_topmost(before) == is_topmost(desktop) ? before
               : is_topmost(desktop) ? HWND_TOPMOST : HWND_TOP;
    SetWindowPos(own, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static BOOL on_desktop;
static int checks_left;

static void CALLBACK recheck(HWND w, UINT msg, UINT_PTR id, DWORD now) {
    (void)w, (void)msg, (void)now;
    HWND own = own_window();
    if (own && on_desktop) place_on_desktop(own);
    if (--checks_left <= 0) KillTimer(NULL, id);
}

/* The focus moved or a window was minimized. Windows raises the desktop a moment later, so look again
   for a short while. Runs on the widget's own thread, from its message loop. */
static void CALLBACK windows_changed(HWINEVENTHOOK hook, DWORD event, HWND w, LONG object, LONG child, DWORD thread, DWORD time) {
    (void)hook, (void)event, (void)w, (void)object, (void)child, (void)thread, (void)time;
    static UINT_PTR timer;
    if (!on_desktop) return;
    if (checks_left > 0) KillTimer(NULL, timer);
    checks_left = 20;
    timer = SetTimer(NULL, 0, 25, recheck);
}

/* Keeps the widget above every window, or on the desktop below them all. */
void widget_set_on_top(int on_top) {
    static BOOL hooked;
    HWND own = own_window();
    if (!own) return;
    if (!hooked) {
        hooked = TRUE;
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, windows_changed, 0, 0, WINEVENT_OUTOFCONTEXT);
        SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, NULL, windows_changed, 0, 0, WINEVENT_OUTOFCONTEXT);
    }
    on_desktop = !on_top;
    if (!on_top) place_on_desktop(own);
    else if (!is_topmost(own)) SetWindowPos(own, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

/* Milliseconds that never go back. */
double widget_now_ms(void) {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* The pointer in the widget's own points. `inside` is 0 when another window is in between.
   `down` is a press that began on the widget: only then does its window hold the mouse capture. */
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

/* The widget's monitor in points, and which edges it can slide past: not onto a taskbar or another monitor. */
typedef struct { float left, top, right, bottom; int free_left, free_top, free_right, free_bottom; } WidgetScreen;

static int nothing_at(LONG x, LONG y) {
    POINT p = { x, y };
    return MonitorFromPoint(p, MONITOR_DEFAULTTONULL) == NULL;
}

void widget_screen(WidgetScreen *out) {
    ZeroMemory(out, sizeof *out);
    HWND own = own_window();
    MONITORINFO mi = { .cbSize = sizeof mi };
    if (!own || !GetMonitorInfoW(MonitorFromWindow(own, MONITOR_DEFAULTTONEAREST), &mi)) return;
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
}

/* Limits the window to one part of it, in points, so clicks beside that part reach what is behind.
   Zero width gives the whole window back. Returns 0 while there is no window. */
int widget_shape(float x, float y, float w, float h) {
    static float last[4];
    static BOOL cleared;
    HWND own = own_window();
    if (!own) return 0;
    if (!cleared) {
        /* Windows would paint its own material where the window is clear. */
        int none = 1; /* DWMSBT_NONE */
        DwmSetWindowAttribute(own, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &none, sizeof none);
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

/* 1 when Windows is set to show no animations. */
int widget_calm(void) {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    return !animate;
}
