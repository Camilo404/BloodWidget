#define COBJMACROS
#include "taskbar.h"
#include "../worker.h"
#include <shellapi.h>
#include <stdlib.h>
#include <uiautomationclient.h>

#define LEAST_GAP 100
#define MOST_BUTTONS 256
#define BAR_EVERY_MS 900
#define BAR_STALE_MS 5000

static const GUID automation_class = { 0xff48dba4, 0x60ef, 0x4201, { 0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e } };
static const GUID automation_interface = { 0x30cbe57d, 0xd9d0, 0x452a, { 0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee } };

static HANDLE bar_wake;
static SRWLOCK bar_lock = SRWLOCK_INIT;
static Taskbar bar_latest;
static ULONGLONG bar_latest_at;

HWND taskbar_window(void) { return FindWindowW(L"Shell_TrayWnd", NULL); }

static int by_start(const void *a, const void *b) {
    LONG x = ((const Span *)a)->from, y = ((const Span *)b)->from;
    return (x > y) - (x < y);
}

static int gaps_between(Span *busy, int n, Span whole, Span *out) {
    int count = 0;
    LONG from = whole.from;
    qsort(busy, (size_t)n, sizeof *busy, by_start);
    for (int i = 0; i <= n && count < MOST_GAPS; i++) {
        LONG to = i < n ? min(busy[i].from, whole.to) : whole.to;
        if (to - from >= LEAST_GAP) out[count++] = (Span){ from, to };
        if (i < n) from = max(from, busy[i].to);
    }
    return count;
}

static BOOL lies_at_bottom(HWND bar, RECT *at) {
    MONITORINFO mi = { .cbSize = sizeof mi };
    APPBARDATA data = { .cbSize = sizeof data };
    if (!IsWindowVisible(bar) || !GetWindowRect(bar, at)) return FALSE;
    if (!GetMonitorInfoW(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), &mi)) return FALSE;
    if (SHAppBarMessage(ABM_GETSTATE, &data) & ABS_AUTOHIDE) return FALSE;
    return at->bottom == mi.rcMonitor.bottom && at->top > mi.rcMonitor.top && at->right - at->left > at->bottom - at->top;
}

static int busy_spans(IUIAutomation *automation, HWND bar, const RECT *at, Span *out) {
    IUIAutomationElement *root = NULL;
    IUIAutomationCondition *is_button = NULL;
    IUIAutomationCacheRequest *cache = NULL;
    IUIAutomationElementArray *all = NULL;
    VARIANT button = { .vt = VT_I4, .lVal = UIA_ButtonControlTypeId };
    int found = 0, n = 0;
    if (SUCCEEDED(IUIAutomation_ElementFromHandle(automation, bar, &root)) && root
        && SUCCEEDED(IUIAutomation_CreatePropertyCondition(automation, UIA_ControlTypePropertyId, button, &is_button))
        && SUCCEEDED(IUIAutomation_CreateCacheRequest(automation, &cache))
        && SUCCEEDED(IUIAutomationCacheRequest_AddProperty(cache, UIA_BoundingRectanglePropertyId))
        && SUCCEEDED(IUIAutomationCacheRequest_AddProperty(cache, UIA_ProcessIdPropertyId))
        && SUCCEEDED(IUIAutomationElement_FindAllBuildCache(root, TreeScope_Descendants, is_button, cache, &all)) && all)
        IUIAutomationElementArray_get_Length(all, &found);
    for (int i = 0; i < found && n < MOST_BUTTONS; i++) {
        IUIAutomationElement *one = NULL;
        RECT r, seen;
        int process = 0;
        if (FAILED(IUIAutomationElementArray_GetElement(all, i, &one)) || !one) continue;
        IUIAutomationElement_get_CachedProcessId(one, &process);
        if ((DWORD)process != GetCurrentProcessId() && SUCCEEDED(IUIAutomationElement_get_CachedBoundingRectangle(one, &r)) && IntersectRect(&seen, &r, at))
            out[n++] = (Span){ seen.left, seen.right };
        IUIAutomationElement_Release(one);
    }
    if (all) IUIAutomationElementArray_Release(all);
    if (cache) IUIAutomationCacheRequest_Release(cache);
    if (is_button) IUIAutomationCondition_Release(is_button);
    if (root) IUIAutomationElement_Release(root);
    return n;
}

static BOOL look_at_taskbar(IUIAutomation *automation, Taskbar *out) {
    Span busy[MOST_BUTTONS + 1];
    RECT tray;
    ZeroMemory(out, sizeof *out);
    HWND bar = taskbar_window();
    if (!bar || !lies_at_bottom(bar, &out->at)) return FALSE;
    int n = busy_spans(automation, bar, &out->at, busy);
    if (!n) return FALSE;
    HWND corner = FindWindowExW(bar, NULL, L"TrayNotifyWnd", NULL);
    if (corner && GetWindowRect(corner, &tray) && tray.right > tray.left) busy[n++] = (Span){ tray.left, tray.right };
    out->count = gaps_between(busy, n, (Span){ out->at.left, out->at.right }, out->gaps);
    return TRUE;
}

static DWORD WINAPI follow_taskbar(void *unused) {
    (void)unused;
    IUIAutomation *automation = NULL;
    ULONGLONG looked_at = 0;
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 0;
    if (FAILED(CoCreateInstance(&automation_class, NULL, CLSCTX_INPROC_SERVER, &automation_interface, (void **)&automation))) return 0;
    for (;;) {
        Taskbar now;
        WaitForSingleObject(bar_wake, INFINITE);
        if (looked_at && GetTickCount64() - looked_at < BAR_EVERY_MS) continue;
        look_at_taskbar(automation, &now);
        looked_at = GetTickCount64();
        AcquireSRWLockExclusive(&bar_lock);
        bar_latest = now;
        bar_latest_at = looked_at;
        ReleaseSRWLockExclusive(&bar_lock);
    }
}

static BOOL guess_taskbar(Taskbar *out) {
    static ULONGLONG asked_at;
    ULONGLONG at = GetTickCount64();
    if (!asked_at) asked_at = at;
    HWND bar = taskbar_window();
    if (at - asked_at > BAR_STALE_MS || !bar || !lies_at_bottom(bar, &out->at)) return FALSE;
    out->gaps[0] = (Span){ out->at.left, out->at.right };
    out->count = 1;
    return TRUE;
}

BOOL taskbar_read(HMONITOR on, Taskbar *out) {
    start_worker(&bar_wake, FALSE, follow_taskbar);
    if (bar_wake) SetEvent(bar_wake);
    AcquireSRWLockShared(&bar_lock);
    *out = bar_latest;
    BOOL looked = bar_latest_at != 0;
    BOOL fresh = looked && GetTickCount64() - bar_latest_at <= BAR_STALE_MS;
    ReleaseSRWLockShared(&bar_lock);
    if (!looked) fresh = guess_taskbar(out);
    return fresh && out->count > 0 && MonitorFromRect(&out->at, MONITOR_DEFAULTTONEAREST) == on;
}
