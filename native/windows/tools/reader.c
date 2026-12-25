#define COBJMACROS
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.media.ocr.h>
#include <windows.graphics.imaging.h>
#include <windows.security.cryptography.h>
#include <stdlib.h>
#include <wchar.h>
#include "reader.h"

#define MARGIN 24
#define ENLARGED_MOST 4000
#define READ_WAIT_MS 15000

typedef __x_ABI_CWindows_CMedia_COcr_CIOcrEngine Engine;
typedef __x_ABI_CWindows_CMedia_COcr_CIOcrEngineStatics EngineStatics;
typedef __x_ABI_CWindows_CMedia_COcr_CIOcrResult Reading;
typedef __x_ABI_CWindows_CMedia_COcr_CIOcrLine ReadLine;
typedef __FIAsyncOperation_1_Windows__CMedia__COcr__COcrResult ReadingOp;
typedef __FIVectorView_1_Windows__CMedia__COcr__COcrLine ReadLines;
typedef __x_ABI_CWindows_CGraphics_CImaging_CISoftwareBitmap Bitmap;
typedef __x_ABI_CWindows_CGraphics_CImaging_CISoftwareBitmapStatics BitmapStatics;
typedef __x_ABI_CWindows_CSecurity_CCryptography_CICryptographicBufferStatics BufferStatics;
typedef __x_ABI_CWindows_CStorage_CStreams_CIBuffer Buffer;

static const IID ENGINE_ID = { 0x5bffa85a, 0x3384, 0x3540, { 0x99, 0x40, 0x69, 0x91, 0x20, 0xd4, 0x28, 0xa8 } };
static const IID BITMAP_ID = { 0xdf0385db, 0x672f, 0x4a9d, { 0x80, 0x6e, 0xc2, 0x44, 0x2f, 0x34, 0x3e, 0x86 } };
static const IID BUFFER_ID = { 0x320b7e22, 0x3cb0, 0x4cdf, { 0x86, 0x63, 0x1d, 0x28, 0x91, 0x00, 0x65, 0xeb } };
static const IID INFO_ID = { 0x00000036, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };

static HRESULT (WINAPI *rt_init)(RO_INIT_TYPE);
static void (WINAPI *rt_leave)(void);
static HRESULT (WINAPI *rt_factory)(HSTRING, REFIID, void **);
static HRESULT (WINAPI *rt_string)(const WCHAR *, UINT32, HSTRING *);
static HRESULT (WINAPI *rt_drop)(HSTRING);
static const WCHAR *(WINAPI *rt_text)(HSTRING, UINT32 *);

static BOOL find_runtime(void) {
    HMODULE runtime = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!runtime) return FALSE;
    *(FARPROC *)&rt_init = GetProcAddress(runtime, "RoInitialize");
    *(FARPROC *)&rt_leave = GetProcAddress(runtime, "RoUninitialize");
    *(FARPROC *)&rt_factory = GetProcAddress(runtime, "RoGetActivationFactory");
    *(FARPROC *)&rt_string = GetProcAddress(runtime, "WindowsCreateString");
    *(FARPROC *)&rt_drop = GetProcAddress(runtime, "WindowsDeleteString");
    *(FARPROC *)&rt_text = GetProcAddress(runtime, "WindowsGetStringRawBuffer");
    return rt_init && rt_leave && rt_factory && rt_string && rt_drop && rt_text;
}

static void *factory(const wchar_t *name, REFIID id) {
    HSTRING text;
    void *out = NULL;
    if (FAILED(rt_string(name, (UINT32)wcslen(name), &text))) return NULL;
    if (FAILED(rt_factory(text, id, &out))) out = NULL;
    rt_drop(text);
    return out;
}

static DWORD between_pixels(DWORD a, DWORD b, DWORD c, DWORD d) {
    DWORD out = 0xff000000;
    for (int shift = 0; shift < 24; shift += 8) {
        DWORD sum = (a >> shift & 255) + (b >> shift & 255) + (c >> shift & 255) + (d >> shift & 255);
        out |= (sum + 2) / 4 << shift;
    }
    return out;
}

static DWORD *enlarge(Pixels from, int *w, int *h) {
    int k = max(from.w, from.h) * 2 <= ENLARGED_MOST ? 2 : 1;
    *w = from.w * k + 2 * MARGIN;
    *h = from.h * k + 2 * MARGIN;
    DWORD *out = malloc((size_t)*w * (size_t)*h * sizeof *out);
    if (!out) return NULL;
    for (int i = 0; i < *w * *h; i++) out[i] = from.px[0] | 0xff000000;
    for (int y = 0; y < from.h * k; y++) {
        const DWORD *row = from.px + (size_t)(y / k) * (size_t)from.stride;
        const DWORD *next = y % k && y / k + 1 < from.h ? row + from.stride : row;
        DWORD *to = out + (size_t)(y + MARGIN) * (size_t)*w + MARGIN;
        for (int x = 0; x < from.w * k; x++) {
            int at = x / k, beside = x % k && at + 1 < from.w ? at + 1 : at;
            to[x] = between_pixels(row[at], row[beside], next[at], next[beside]);
        }
    }
    return out;
}

static Bitmap *bitmap_of(Pixels from) {
    int w, h;
    DWORD *px = enlarge(from, &w, &h);
    BufferStatics *buffers = px ? factory(L"Windows.Security.Cryptography.CryptographicBuffer", &BUFFER_ID) : NULL;
    BitmapStatics *bitmaps = px ? factory(L"Windows.Graphics.Imaging.SoftwareBitmap", &BITMAP_ID) : NULL;
    Buffer *buffer = NULL;
    Bitmap *out = NULL;
    if (buffers && bitmaps && SUCCEEDED(buffers->lpVtbl->CreateFromByteArray(buffers, (UINT32)w * (UINT32)h * 4, (BYTE *)px, &buffer)) && buffer)
        if (FAILED(bitmaps->lpVtbl->CreateCopyFromBuffer(bitmaps, buffer, BitmapPixelFormat_Bgra8, w, h, &out))) out = NULL;
    if (buffer) buffer->lpVtbl->Release(buffer);
    if (bitmaps) bitmaps->lpVtbl->Release(bitmaps);
    if (buffers) buffers->lpVtbl->Release(buffers);
    free(px);
    return out;
}

static BOOL reading_ends(ReadingOp *op) {
    IAsyncInfo *info;
    AsyncStatus status = Started;
    if (FAILED(op->lpVtbl->QueryInterface(op, &INFO_ID, (void **)&info))) return FALSE;
    for (int waited = 0; waited < READ_WAIT_MS && SUCCEEDED(IAsyncInfo_get_Status(info, &status)) && status == Started; waited += 5) Sleep(5);
    if (status == Started) IAsyncInfo_Cancel(info);
    IAsyncInfo_Release(info);
    return status == Completed;
}

static int add_line(wchar_t *out, int at, int room, const wchar_t *text, int len) {
    int gap = at ? 2 : 0;
    if (len <= 0 || at + gap + len >= room) return at;
    if (gap) wmemcpy(out + at, L"\r\n", 2);
    wmemcpy(out + at + gap, text, (size_t)len);
    out[at + gap + len] = 0;
    return at + gap + len;
}

static void write_lines(Reading *reading, wchar_t *out, int room) {
    ReadLines *lines = NULL;
    unsigned int count = 0;
    int at = 0;
    if (FAILED(reading->lpVtbl->get_Lines(reading, &lines)) || !lines) return;
    lines->lpVtbl->get_Size(lines, &count);
    for (unsigned int i = 0; i < count; i++) {
        ReadLine *line = NULL;
        HSTRING text = NULL;
        UINT32 len = 0;
        if (FAILED(lines->lpVtbl->GetAt(lines, i, &line)) || !line) continue;
        if (SUCCEEDED(line->lpVtbl->get_Text(line, &text))) {
            const WCHAR *said = rt_text(text, &len);
            at = add_line(out, at, room, said, (int)len);
            rt_drop(text);
        }
        line->lpVtbl->Release(line);
    }
    lines->lpVtbl->Release(lines);
}

static int letters_in(const wchar_t *text) {
    int n = 0;
    for (; *text; text++) if (*text > L' ') n++;
    return n;
}

int read_text(Pixels from, wchar_t *out, int room) {
    out[0] = 0;
    if (!find_runtime()) return NO_READER;
    HRESULT entered = rt_init(RO_INIT_MULTITHREADED);
    EngineStatics *engines = factory(L"Windows.Media.Ocr.OcrEngine", &ENGINE_ID);
    Engine *engine = NULL;
    if (engines) {
        if (FAILED(engines->lpVtbl->TryCreateFromUserProfileLanguages(engines, &engine))) engine = NULL;
        engines->lpVtbl->Release(engines);
    }
    Bitmap *picture = engine ? bitmap_of(from) : NULL;
    ReadingOp *op = NULL;
    Reading *reading = NULL;
    if (picture && SUCCEEDED(engine->lpVtbl->RecognizeAsync(engine, picture, &op)) && op) {
        if (reading_ends(op) && SUCCEEDED(op->lpVtbl->GetResults(op, &reading)) && reading) {
            write_lines(reading, out, room);
            reading->lpVtbl->Release(reading);
        }
        op->lpVtbl->Release(op);
    }
    if (picture) picture->lpVtbl->Release(picture);
    BOOL able = engine != NULL;
    if (engine) engine->lpVtbl->Release(engine);
    if (SUCCEEDED(entered)) rt_leave();
    return able ? letters_in(out) : NO_READER;
}
