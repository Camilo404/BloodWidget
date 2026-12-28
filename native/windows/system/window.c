#include <windows.h>
#include <dwmapi.h>
#include <powrprof.h>
#include <wchar.h>
#include "taskbar.h"

#define KEEP_PLACE (SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)
#define CORNER_ATTRIBUTE 33
#define CORNER_SQUARE 1
#define BORDER_ATTRIBUTE 34
#define BORDER_NONE 0xFFFFFFFE
#define RECHECKS 20
#define RECHECK_MS 25

static DWORD process_of(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid;
}

static HWND own_titled(const wchar_t *title) {
    HWND w = NULL;
    while ((w = FindWindowExW(NULL, w, L"BloodUiWindowClass", title)) && process_of(w) != GetCurrentProcessId()) {}
    return w;
}

static HWND own_window(void) {
    static HWND own;
    if (!own || process_of(own) != GetCurrentProcessId()) own = own_titled(L"BloodWidget");
    return own;
}

static HMONITOR monitor_of(HWND w) { return MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST); }

static HANDLE call;

int widget_first_instance(void) {
    if (!GetEnvironmentVariableW(L"BLOOD_UI_CLEARTYPE", NULL, 0)) SetEnvironmentVariableW(L"BLOOD_UI_CLEARTYPE", L"0");
    HANDLE m = CreateMutexW(NULL, FALSE, L"Local\\BloodWidget.SingleInstance");
    BOOL first = !(m && GetLastError() == ERROR_ALREADY_EXISTS);
    call = CreateEventW(NULL, FALSE, FALSE, L"Local\\BloodWidget.Show");
    if (!first && call) SetEvent(call);
    return first;
}

int widget_called(void) { return call && WaitForSingleObject(call, 0) == WAIT_OBJECT_0; }

static float scale_of(HWND w) { return (float)GetDpiForWindow(w) / 96.0f; }

static float zoom = 1.0f;
static BOOL reshape;

void widget_zoom(float k) {
    reshape = k != zoom;
    zoom = k;
}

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
            cover = process_of(front) != GetCurrentProcessId() && is_full_screen(front) ? front : NULL;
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

void widget_pointer(WidgetPointer *out) {
    ZeroMemory(out, sizeof *out);
    HWND own = own_window();
    POINT p;
    RECT r;
    if (!own || !GetCursorPos(&p) || !GetWindowRect(own, &r)) return;
    float dpi = scale_of(own), scale = dpi * zoom;
    out->desk_x = (float)p.x / dpi;
    out->desk_y = (float)p.y / dpi;
    out->x = (float)(p.x - r.left) / scale;
    out->y = (float)(p.y - r.top) / scale;
    out->inside = GetAncestor(WindowFromPoint(p), GA_ROOT) == own;
    out->down = GetCapture() == own;
}

static int nothing_at(LONG x, LONG y) {
    POINT p = { x, y };
    return MonitorFromPoint(p, MONITOR_DEFAULTTONULL) == NULL;
}

void widget_screen(WidgetScreen *out, int with_taskbar) {
    ZeroMemory(out, sizeof *out);
    HWND own = own_window();
    MONITORINFO mi = { .cbSize = sizeof mi };
    if (!own || !GetMonitorInfoW(monitor_of(own), &mi)) return;
    float scale = scale_of(own) * zoom;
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

static void remove_frame(HWND w) {
    DWORD corner = CORNER_SQUARE, border = BORDER_NONE;
    DwmSetWindowAttribute(w, CORNER_ATTRIBUTE, &corner, sizeof corner);
    DwmSetWindowAttribute(w, BORDER_ATTRIBUTE, &border, sizeof border);
}

int widget_shape(float x, float y, float w, float h) {
    static float last[4];
    HWND own = own_window();
    if (!own) return 0;
    remove_frame(own);
    float now[4] = { x, y, w, h };
    if (!reshape && !memcmp(now, last, sizeof now)) return 1;
    HRGN part = NULL;
    if (w > 0.0f) {
        float scale = scale_of(own) * zoom;
        part = CreateRectRgn((int)(x * scale), (int)(y * scale), (int)((x + w) * scale + 0.99f), (int)((y + h) * scale + 0.99f));
        if (!part) return 0;
    }
    if (!SetWindowRgn(own, part, FALSE)) {
        if (part) DeleteObject(part);
        return 0;
    }
    memcpy(last, now, sizeof now);
    reshape = FALSE;
    return 1;
}

static BOOL display_in_use(void) {
    ULONG state = 0;
    return !CallNtPowerInformation(SystemExecutionState, NULL, 0, &state, sizeof state) && (state & ES_DISPLAY_REQUIRED);
}

static BOOL escaped(HWND own) {
    if (!(GetAsyncKeyState(VK_ESCAPE) & 0x8001)) return FALSE;
    HWND front = GetForegroundWindow();
    return !front || process_of(front) == GetCurrentProcessId() || monitor_of(front) == monitor_of(own);
}

void widget_rest(WidgetRest *out) {
    ZeroMemory(out, sizeof *out);
    HWND own = own_window();
    MONITORINFO mi = { .cbSize = sizeof mi };
    POINT hand = { 0 };
    LASTINPUTINFO last = { .cbSize = sizeof last };
    if (!own || !GetMonitorInfoW(monitor_of(own), &mi) || !GetLastInputInfo(&last)) return;
    float scale = scale_of(own);
    out->scale = scale;
    out->x = (float)mi.rcMonitor.left / scale;
    out->y = (float)mi.rcMonitor.top / scale;
    out->w = (float)(mi.rcMonitor.right - mi.rcMonitor.left) / scale;
    out->h = (float)(mi.rcMonitor.bottom - mi.rcMonitor.top) / scale;
    GetCursorPos(&hand);
    out->hand_x = (float)(hand.x - mi.rcMonitor.left) / scale;
    out->hand_y = (float)(hand.y - mi.rcMonitor.top) / scale;
    out->leave = escaped(own);
    out->idle_ms = (float)(DWORD)(GetTickCount() - last.dwTime);
    out->busy = widget_covered() || display_in_use();
}

void widget_attend(int on, int hide) {
    static int hidden, focused;
    static HWND before;
    if (hidden != hide) {
        hidden = hide;
        ShowCursor(!hide);
    }
    HWND front = GetForegroundWindow();
    BOOL ours = front && process_of(front) == GetCurrentProcessId();
    if (on && !focused) {
        HWND ambient = own_titled(L"BloodWidget ambient");
        if (!ambient) return;
        remove_frame(ambient);
        if (!ours) before = front;
        focused = front == ambient || SetForegroundWindow(ambient);
    } else if (!on) {
        if (ours && before && IsWindow(before)) SetForegroundWindow(before);
        before = NULL;
        focused = 0;
    }
}

int widget_calm(void) {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    return !animate;
}
