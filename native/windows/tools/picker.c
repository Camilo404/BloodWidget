#include <windows.h>
#include <windowsx.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include "reader.h"
#include "../../shared/widget.h"

#define CELLS 17
#define CELL 9
#define LABEL_H 28
#define AWAY 22
#define HINT_W 420
#define HINT_H 34
#define SMALLEST_DRAG 6
#define MOST_TEXT 65536
#define ESCAPE_MS 40
#define PICK_GROUND RGB(9, 9, 9)
#define PICK_INK RGB(242, 242, 242)
#define PICK_RED RGB(220, 32, 57)

typedef struct { HDC dc; HBITMAP bitmap; HGDIOBJ before; DWORD *px; } Sheet;

typedef struct {
    int what, english, scale, done, active, dragging;
    RECT all;
    POINT hand, from;
    Sheet shot, dim, back;
    HFONT font;
} Picking;

static SRWLOCK pick_lock = SRWLOCK_INIT;
static WidgetPick pick_shared;
static Picking picking;

static void tell_pick(int state) {
    AcquireSRWLockExclusive(&pick_lock);
    pick_shared.state = state;
    ReleaseSRWLockExclusive(&pick_lock);
}

static void end_pick(int kind, int result, int value) {
    AcquireSRWLockExclusive(&pick_lock);
    pick_shared = (WidgetPick){ pick_shared.serial + 1, PICK_IDLE, kind, result, value };
    ReleaseSRWLockExclusive(&pick_lock);
}

static void color_name(DWORD color, wchar_t out[8]) { swprintf(out, 8, L"#%06X", (unsigned)(color & 0xffffff)); }

static RECT dragged(POINT a, POINT b) { return (RECT){ min(a.x, b.x), min(a.y, b.y), max(a.x, b.x), max(a.y, b.y) }; }

static RECT lens_at(POINT hand, RECT screen, int scale) {
    int w = CELLS * (CELL * scale / 96), h = w + LABEL_H * scale / 96, away = AWAY * scale / 96;
    int x = hand.x + away + w <= screen.right ? hand.x + away : hand.x - away - w;
    int y = hand.y + away + h <= screen.bottom ? hand.y + away : hand.y - away - h;
    return (RECT){ x, y, x + w, y + h };
}

static BOOL copy_text(const wchar_t *text) {
    HWND owner = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    size_t size = (wcslen(text) + 1) * sizeof *text;
    HGLOBAL data = owner ? GlobalAlloc(GMEM_MOVEABLE, size) : NULL;
    BOOL opened = FALSE, ok = FALSE;
    for (int i = 0; data && i < 20 && !(opened = OpenClipboard(owner)); i++) Sleep(10);
    if (opened) {
        void *to = GlobalLock(data);
        if (to) {
            memcpy(to, text, size);
            GlobalUnlock(data);
            ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
        }
        CloseClipboard();
    }
    if (data && !ok) GlobalFree(data);
    if (owner) DestroyWindow(owner);
    return ok;
}

static BOOL open_sheet(Sheet *s, int w, int h) {
    BITMAPINFO info = { .bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 } };
    s->dc = CreateCompatibleDC(NULL);
    s->bitmap = s->dc ? CreateDIBSection(s->dc, &info, DIB_RGB_COLORS, (void **)&s->px, NULL, 0) : NULL;
    if (s->bitmap) s->before = SelectObject(s->dc, s->bitmap);
    return s->bitmap != NULL;
}

static void close_sheet(Sheet *s) {
    if (s->bitmap) {
        SelectObject(s->dc, s->before);
        DeleteObject(s->bitmap);
    }
    if (s->dc) DeleteDC(s->dc);
    *s = (Sheet){ 0 };
}

static int wide(void) { return picking.all.right - picking.all.left; }
static int tall(void) { return picking.all.bottom - picking.all.top; }

static RECT screen_at(POINT p) {
    MONITORINFO mi = { .cbSize = sizeof mi };
    POINT desk = { p.x + picking.all.left, p.y + picking.all.top };
    GetMonitorInfoW(MonitorFromPoint(desk, MONITOR_DEFAULTTONEAREST), &mi);
    OffsetRect(&mi.rcMonitor, -picking.all.left, -picking.all.top);
    return mi.rcMonitor;
}

static DWORD pixel_at(int x, int y) {
    if (x < 0 || y < 0 || x >= wide() || y >= tall()) return 0;
    return picking.shot.px[(size_t)y * (size_t)wide() + (size_t)x] & 0xffffff;
}

static COLORREF paint_of(DWORD px) { return RGB(px >> 16 & 255, px >> 8 & 255, px & 255); }

static void fill(HDC dc, RECT at, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &at, GetStockObject(DC_BRUSH));
}

static void frame(HDC dc, RECT at, COLORREF color) {
    SetDCBrushColor(dc, color);
    FrameRect(dc, &at, GetStockObject(DC_BRUSH));
}

static void write_words(HDC dc, RECT at, const wchar_t *text) {
    HGDIOBJ before = SelectObject(dc, picking.font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, PICK_INK);
    DrawTextW(dc, text, -1, &at, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, before);
}

static RECT hint_spot(void) {
    RECT s = screen_at(picking.from);
    int w = HINT_W * picking.scale / 96, h = HINT_H * picking.scale / 96, x = (s.left + s.right - w) / 2, y = s.top + h;
    return (RECT){ x, y, x + w, y + h };
}

static void paint_lens(HDC dc) {
    RECT at = lens_at(picking.hand, screen_at(picking.hand), picking.scale);
    int cell = (at.right - at.left) / CELLS, middle = CELLS / 2;
    fill(dc, at, PICK_GROUND);
    for (int row = 0; row < CELLS; row++) {
        for (int col = 0; col < CELLS; col++) {
            RECT one = { at.left + col * cell, at.top + row * cell, at.left + (col + 1) * cell, at.top + (row + 1) * cell };
            fill(dc, one, paint_of(pixel_at(picking.hand.x + col - middle, picking.hand.y + row - middle)));
        }
    }
    RECT eye = { at.left + middle * cell, at.top + middle * cell, at.left + (middle + 1) * cell, at.top + (middle + 1) * cell };
    frame(dc, eye, PICK_INK);
    InflateRect(&eye, 1, 1);
    frame(dc, eye, PICK_GROUND);
    wchar_t name[8];
    DWORD color = pixel_at(picking.hand.x, picking.hand.y);
    color_name(color, name);
    RECT label = { at.left, at.top + CELLS * cell, at.right, at.bottom };
    fill(dc, label, PICK_GROUND);
    int side = (label.bottom - label.top) / 2;
    RECT chip = { label.left + side / 2, label.top + side / 2, label.left + side / 2 + side, label.top + side / 2 + side };
    fill(dc, chip, paint_of(color));
    frame(dc, chip, PICK_INK);
    label.left = chip.right;
    write_words(dc, label, name);
    frame(dc, at, PICK_RED);
}

static void paint_hint(HDC dc) {
    static const wchar_t *const words[2][2] = {
        { L"Clic: copiar el color  \x00b7  Esc: salir", L"Click: copy the color  \x00b7  Esc: leave" },
        { L"Arrastra sobre el texto  \x00b7  Esc: salir", L"Drag over the text  \x00b7  Esc: leave" },
    };
    RECT at = hint_spot();
    fill(dc, at, PICK_GROUND);
    frame(dc, at, PICK_RED);
    write_words(dc, at, words[picking.what == PICK_TEXT][picking.english != 0]);
}

static void paint_picking(HWND w) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps), back = picking.back.dc;
    RECT r = ps.rcPaint;
    BOOL text = picking.what == PICK_TEXT;
    int saved = SaveDC(back);
    IntersectClipRect(back, r.left, r.top, r.right, r.bottom);
    BitBlt(back, r.left, r.top, r.right - r.left, r.bottom - r.top, text ? picking.dim.dc : picking.shot.dc, r.left, r.top, SRCCOPY);
    if (picking.dragging) {
        RECT s = dragged(picking.from, picking.hand);
        BitBlt(back, s.left, s.top, s.right - s.left, s.bottom - s.top, picking.shot.dc, s.left, s.top, SRCCOPY);
        InflateRect(&s, 1, 1);
        frame(back, s, PICK_RED);
    } else paint_hint(back);
    if (!text) paint_lens(back);
    RestoreDC(back, saved);
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, back, r.left, r.top, SRCCOPY);
    EndPaint(w, &ps);
}

static void touch_spot(HWND w) {
    RECT at = picking.dragging ? dragged(picking.from, picking.hand) : lens_at(picking.hand, screen_at(picking.hand), picking.scale);
    InflateRect(&at, 2, 2);
    if (picking.dragging || picking.what == PICK_COLOR) InvalidateRect(w, &at, FALSE);
}

static void move_hand(HWND w, LPARAM at) {
    touch_spot(w);
    picking.hand = (POINT){ GET_X_LPARAM(at), GET_Y_LPARAM(at) };
    touch_spot(w);
}

static void nudge(WPARAM key) {
    POINT p;
    int step = GetKeyState(VK_SHIFT) < 0 ? 10 : 1;
    if (!GetCursorPos(&p)) return;
    SetCursorPos(p.x + (key == VK_RIGHT ? step : key == VK_LEFT ? -step : 0), p.y + (key == VK_DOWN ? step : key == VK_UP ? -step : 0));
}

static BOOL large_enough(RECT r) { return r.right - r.left >= SMALLEST_DRAG && r.bottom - r.top >= SMALLEST_DRAG; }

static LRESULT CALLBACK on_picker(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint_picking(w); return 0;
    case WM_MOUSEMOVE: move_hand(w, lp); return 0;
    case WM_LBUTTONDOWN:
        move_hand(w, lp);
        if (picking.what == PICK_COLOR) picking.done = 1;
        else {
            picking.from = picking.hand;
            picking.dragging = 1;
            SetCapture(w);
            InvalidateRect(w, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (!picking.dragging) return 0;
        move_hand(w, lp);
        ReleaseCapture();
        if (large_enough(dragged(picking.from, picking.hand))) picking.done = 1;
        else {
            picking.dragging = 0;
            InvalidateRect(w, NULL, FALSE);
        }
        return 0;
    case WM_RBUTTONUP: picking.done = -1; return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) picking.done = -1;
        else if (wp == VK_RETURN && picking.what == PICK_COLOR) picking.done = 1;
        else if (wp >= VK_LEFT && wp <= VK_DOWN) nudge(wp);
        return 0;
    case WM_TIMER:
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) picking.done = -1;
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) picking.active = 1;
        else if (picking.active && !picking.done) picking.done = -1;
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_CLOSE: picking.done = -1; return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static BOOL take_screen(void) {
    HDC screen = GetDC(NULL);
    int w = wide(), h = tall();
    BOOL text = picking.what == PICK_TEXT;
    BOOL ok = screen && open_sheet(&picking.shot, w, h) && open_sheet(&picking.back, w, h) && (!text || open_sheet(&picking.dim, w, h))
        && BitBlt(picking.shot.dc, 0, 0, w, h, screen, picking.all.left, picking.all.top, SRCCOPY | CAPTUREBLT);
    if (screen) ReleaseDC(NULL, screen);
    GdiFlush();
    if (ok && text) for (int i = 0; i < w * h; i++) picking.dim.px[i] = picking.shot.px[i] >> 1 & 0x7f7f7f;
    return ok;
}

static BOOL show_picker(void) {
    HINSTANCE self = GetModuleHandleW(NULL);
    WNDCLASSEXW look = { .cbSize = sizeof look, .lpfnWndProc = on_picker, .hInstance = self, .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_CROSS), .lpszClassName = L"BloodWidgetPicker" };
    RegisterClassExW(&look);
    HWND before = GetForegroundWindow();
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, look.lpszClassName, L"BloodWidget picker", WS_POPUP,
        picking.all.left, picking.all.top, wide(), tall(), NULL, NULL, self, NULL);
    if (!w) return FALSE;
    ShowWindow(w, SW_SHOW);
    SetForegroundWindow(w);
    SetTimer(w, 1, ESCAPE_MS, NULL);
    MSG msg;
    while (!picking.done && GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    BOOL ours = GetForegroundWindow() == w;
    ShowWindow(w, SW_HIDE);
    if (ours && before && IsWindow(before)) SetForegroundWindow(before);
    DestroyWindow(w);
    return picking.done > 0;
}

static void finish_color(void) {
    wchar_t name[8];
    DWORD color = pixel_at(picking.hand.x, picking.hand.y);
    color_name(color, name);
    end_pick(PICK_COLOR, copy_text(name) ? PICK_DONE : PICK_FAILED, (int)color);
}

static void finish_text(void) {
    RECT r = dragged(picking.from, picking.hand), all = { 0, 0, wide(), tall() }, part;
    wchar_t *text = malloc(MOST_TEXT * sizeof *text);
    if (!text || !IntersectRect(&part, &r, &all)) end_pick(PICK_TEXT, PICK_FAILED, 0);
    else {
        tell_pick(PICK_READING);
        Pixels from = { picking.shot.px + (size_t)part.top * (size_t)wide() + part.left, wide(), part.right - part.left, part.bottom - part.top };
        int n = read_text(from, text, MOST_TEXT);
        end_pick(PICK_TEXT, n == NO_READER ? PICK_NO_READER : n > 0 && !copy_text(text) ? PICK_FAILED : PICK_DONE, max(n, 0));
    }
    free(text);
}

static DWORD WINAPI pick_run(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    picking.all = (RECT){ x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
    GetCursorPos(&picking.hand);
    picking.hand.x -= x;
    picking.hand.y -= y;
    picking.from = picking.hand;
    picking.scale = (int)GetDpiForSystem();
    picking.font = CreateFontW(-14 * picking.scale / 96, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Cascadia Mono");
    if (!take_screen()) end_pick(picking.what, PICK_FAILED, 0);
    else if (!show_picker()) end_pick(picking.what, PICK_CANCELLED, 0);
    else if (picking.what == PICK_COLOR) finish_color();
    else finish_text();
    close_sheet(&picking.shot);
    close_sheet(&picking.dim);
    close_sheet(&picking.back);
    if (picking.font) DeleteObject(picking.font);
    return 0;
}

int widget_can_pick(void) { return 1; }

void widget_picked(WidgetPick *out) {
    AcquireSRWLockShared(&pick_lock);
    *out = pick_shared;
    ReleaseSRWLockShared(&pick_lock);
}

void widget_pick(int what, int english) {
    static HANDLE thread;
    if (thread && WaitForSingleObject(thread, 0) == WAIT_TIMEOUT) return;
    if (thread) CloseHandle(thread);
    picking = (Picking){ .what = what, .english = english };
    tell_pick(PICK_CHOOSING);
    thread = CreateThread(NULL, 0, pick_run, NULL, 0, NULL);
    if (!thread) end_pick(what, PICK_FAILED, 0);
}

int widget_copy_color(unsigned int color) {
    wchar_t name[8];
    color_name(color, name);
    return copy_text(name);
}
