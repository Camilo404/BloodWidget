/* What is playing and its picture, from the media controls Windows shares between apps. A thread of its own asks, so a
   slow player never holds up the drawing. */
#define COBJMACROS
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.media.control.h>
#include <windows.storage.streams.h>
#include "cover.h"

typedef struct {
    int state;         /* 0 nothing, 1 paused, 2 playing */
    float progress;    /* 0 to 1, or -1 when the player does not say */
    unsigned int cover, cover_w, cover_h; /* a new number for each new picture; no size when there is none */
    unsigned int accent; /* a color from the picture, 0xRRGGBB, readable on black; 0 without a picture */
    unsigned int title_len, artist_len;
    unsigned char title[160], artist[96]; /* UTF-8, cut at a whole character */
} MediaTrack;

typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionManager Manager;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionManagerStatics ManagerStatics;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSession Session;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionMediaProperties Properties;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionPlaybackInfo Playback;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionTimelineProperties Timeline;
typedef __FIAsyncOperation_1_Windows__CMedia__CControl__CGlobalSystemMediaTransportControlsSessionManager ManagerOp;
typedef __FIAsyncOperation_1_Windows__CMedia__CControl__CGlobalSystemMediaTransportControlsSessionMediaProperties PropertiesOp;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference StreamReference;
typedef __FIAsyncOperation_1_Windows__CStorage__CStreams__CIRandomAccessStreamWithContentType StreamOp;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamWithContentType PictureStream;

static const IID STATICS_ID = { 0x2050c4ee, 0x11a0, 0x57de, { 0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45 } };
static const IID STREAM_ID = { 0x0000000c, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID ASYNC_ID = { 0x00000036, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };

/* Loaded by hand: the program then needs no further import library. */
static HRESULT (WINAPI *ro_init)(RO_INIT_TYPE);
static HRESULT (WINAPI *ro_factory)(HSTRING, REFIID, void **);
static HRESULT (WINAPI *hs_create)(const WCHAR *, UINT32, HSTRING *);
static HRESULT (WINAPI *hs_delete)(HSTRING);
static const WCHAR *(WINAPI *hs_text)(HSTRING, UINT32 *);

static HRESULT (WINAPI *stream_over)(IUnknown *, REFIID, void **);

static SRWLOCK lock = SRWLOCK_INIT;
static MediaTrack shared;
static unsigned char shared_cover[COVER_W * COVER_H * 4]; /* RGBA, rows without gaps */
static HANDLE wake;
static volatile LONG wanted; /* 1 play or pause, 2 next, 3 previous */

/* Waits for a WinRT operation, two seconds at most. */
static BOOL finish(void *op) {
    IAsyncInfo *info;
    AsyncStatus status = Started;
    if (FAILED(IUnknown_QueryInterface((IUnknown *)op, &ASYNC_ID, (void **)&info))) return FALSE;
    for (int i = 0; i < 400 && SUCCEEDED(IAsyncInfo_get_Status(info, &status)) && status == Started; i++) Sleep(5);
    if (status == Started) IAsyncInfo_Cancel(info);
    IAsyncInfo_Release(info);
    return status == Completed;
}

static unsigned int utf8(HSTRING from, unsigned char *out, int room) {
    UINT32 len = 0;
    const WCHAR *text = hs_text(from, &len);
    char all[4096];
    int n = len ? WideCharToMultiByte(CP_UTF8, 0, text, (int)(len < 1000 ? len : 1000), all, sizeof all, NULL, NULL) : 0;
    if (n > room) for (n = room; n > 0 && ((unsigned char)all[n] & 0xc0) == 0x80;) n--;
    for (int i = 0; i < n; i++) out[i] = (unsigned char)all[i] < 32 ? ' ' : (unsigned char)all[i];
    hs_delete(from);
    return (unsigned int)n;
}

static Manager *open_manager(void) {
    static const WCHAR name[] = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    HSTRING id;
    ManagerStatics *statics = NULL;
    ManagerOp *op = NULL;
    Manager *manager = NULL;
    if (FAILED(hs_create(name, ARRAYSIZE(name) - 1, &id))) return NULL;
    HRESULT hr = ro_factory(id, &STATICS_ID, (void **)&statics);
    hs_delete(id);
    if (FAILED(hr)) return NULL;
    if (SUCCEEDED(statics->lpVtbl->RequestAsync(statics, &op)) && op) {
        if (finish(op)) op->lpVtbl->GetResults(op, &manager);
        op->lpVtbl->Release(op);
    }
    statics->lpVtbl->Release(statics);
    return manager;
}

static BOOL read_cover(Properties *p, Cover *out) {
    StreamReference *ref = NULL;
    StreamOp *op = NULL;
    PictureStream *picture = NULL;
    IStream *stream = NULL;
    BOOL ok = FALSE;
    out->w = out->h = 0;
    if (!stream_over || FAILED(p->lpVtbl->get_Thumbnail(p, &ref)) || !ref) return FALSE;
    if (SUCCEEDED(ref->lpVtbl->OpenReadAsync(ref, &op)) && op) {
        if (finish(op) && SUCCEEDED(op->lpVtbl->GetResults(op, &picture)) && picture) {
            if (SUCCEEDED(stream_over((IUnknown *)picture, &STREAM_ID, (void **)&stream))) {
                ok = cover_decode(stream, out);
                IStream_Release(stream);
            }
            picture->lpVtbl->Release(picture);
        }
        op->lpVtbl->Release(op);
    }
    ref->lpVtbl->Release(ref);
    if (!ok) out->w = out->h = 0;
    return ok;
}

/* Keeps the picture up to date. Players often change the name first and the picture a little later, so
   after a new name it looks several times, and now and then after that. */
static void follow_cover(Properties *p, MediaTrack *now) {
    static Cover fresh, shown;
    static unsigned int number, looks, accent;
    static MediaTrack last;
    BOOL renamed = now->title_len != last.title_len || memcmp(now->title, last.title, sizeof last.title)
                || now->artist_len != last.artist_len || memcmp(now->artist, last.artist, sizeof last.artist);
    if (renamed) looks = 0;
    last = *now;
    if (looks++ < 8 || looks % 10 == 0) {
        /* One failure right after a new name is not the end of the old picture: the new one may be on its way. */
        if (read_cover(p, &fresh) || looks >= 4) {
            if (fresh.w != shown.w || memcmp(fresh.pixels, shown.pixels, fresh.w * fresh.h * 4)) {
                shown = fresh;
                accent = cover_accent(&shown);
                AcquireSRWLockExclusive(&lock);
                memcpy(shared_cover, shown.pixels, sizeof shared_cover);
                ReleaseSRWLockExclusive(&lock);
                number++;
            }
        }
    }
    now->cover = number;
    now->cover_w = shown.w;
    now->cover_h = shown.h;
    now->accent = accent;
}

static void read_names(Session *session, MediaTrack *out) {
    PropertiesOp *op = NULL;
    Properties *p = NULL;
    HSTRING text = NULL;
    if (FAILED(session->lpVtbl->TryGetMediaPropertiesAsync(session, &op)) || !op) return;
    if (finish(op) && SUCCEEDED(op->lpVtbl->GetResults(op, &p)) && p) {
        if (SUCCEEDED(p->lpVtbl->get_Title(p, &text))) out->title_len = utf8(text, out->title, sizeof out->title);
        text = NULL;
        if (SUCCEEDED(p->lpVtbl->get_Artist(p, &text))) out->artist_len = utf8(text, out->artist, sizeof out->artist);
        follow_cover(p, out);
        p->lpVtbl->Release(p);
    }
    op->lpVtbl->Release(op);
}

/* Players report the position now and then, with the time they did. */
static float read_progress(Session *session, BOOL playing) {
    Timeline *t = NULL;
    struct __x_ABI_CWindows_CFoundation_CTimeSpan start = { 0 }, end = { 0 }, at = { 0 };
    struct __x_ABI_CWindows_CFoundation_CDateTime said = { 0 };
    if (FAILED(session->lpVtbl->GetTimelineProperties(session, &t)) || !t) return -1.0f;
    t->lpVtbl->get_StartTime(t, &start);
    t->lpVtbl->get_EndTime(t, &end);
    t->lpVtbl->get_Position(t, &at);
    t->lpVtbl->get_LastUpdatedTime(t, &said);
    t->lpVtbl->Release(t);
    INT64 whole = end.Duration - start.Duration, done = at.Duration - start.Duration;
    if (whole <= 0) return -1.0f;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    INT64 since = (INT64)(((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - said.UniversalTime;
    if (playing && said.UniversalTime > 0 && since > 0) done += since;
    return done <= 0 ? 0.0f : done >= whole ? 1.0f : (float)((double)done / (double)whole);
}

static void obey(Session *session, LONG what) {
    __FIAsyncOperation_1_boolean *op = NULL;
    HRESULT hr = what == 1 ? session->lpVtbl->TryTogglePlayPauseAsync(session, &op)
               : what == 2 ? session->lpVtbl->TrySkipNextAsync(session, &op)
               : session->lpVtbl->TrySkipPreviousAsync(session, &op);
    if (SUCCEEDED(hr) && op) {
        finish(op);
        op->lpVtbl->Release(op);
    }
}

static DWORD WINAPI follow_player(void *unused) {
    (void)unused;
    HMODULE lib = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return 0;
    *(FARPROC *)&ro_init = GetProcAddress(lib, "RoInitialize");
    *(FARPROC *)&ro_factory = GetProcAddress(lib, "RoGetActivationFactory");
    *(FARPROC *)&hs_create = GetProcAddress(lib, "WindowsCreateString");
    *(FARPROC *)&hs_delete = GetProcAddress(lib, "WindowsDeleteString");
    *(FARPROC *)&hs_text = GetProcAddress(lib, "WindowsGetStringRawBuffer");
    HMODULE shell = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (shell) *(FARPROC *)&stream_over = GetProcAddress(shell, "CreateStreamOverRandomAccessStream");
    if (!ro_init || !ro_factory || !hs_create || !hs_delete || !hs_text || FAILED(ro_init(RO_INIT_MULTITHREADED))) return 0;
    Manager *manager = NULL;
    for (int hurry = 0;;) {
        /* After an order, look more often: the player takes a moment to change song. */
        WaitForSingleObject(wake, hurry > 0 ? 150 : 1000);
        if (hurry > 0) hurry--;
        LONG what = InterlockedExchange(&wanted, 0);
        MediaTrack now = { .progress = -1.0f };
        Session *session = NULL;
        if (!manager) manager = open_manager();
        if (manager && FAILED(manager->lpVtbl->GetCurrentSession(manager, &session))) {
            manager->lpVtbl->Release(manager); /* the service restarted: connect again */
            manager = NULL;
            session = NULL;
        }
        if (session) {
            Playback *info = NULL;
            __x_ABI_CWindows_CMedia_CControl_CGlobalSystemMediaTransportControlsSessionPlaybackStatus status = 0;
            if (what) {
                obey(session, what);
                hurry = 10;
            }
            if (SUCCEEDED(session->lpVtbl->GetPlaybackInfo(session, &info)) && info) {
                info->lpVtbl->get_PlaybackStatus(info, &status);
                info->lpVtbl->Release(info);
            }
            /* 0 closed, 1 opened, 2 changing, 3 stopped, 4 playing, 5 paused */
            now.state = status == 4 ? 2 : status == 2 ? shared.state : status == 0 ? 0 : 1;
            if (now.state) {
                read_names(session, &now);
                now.progress = read_progress(session, now.state == 2);
            }
            session->lpVtbl->Release(session);
        }
        AcquireSRWLockExclusive(&lock);
        shared = now;
        ReleaseSRWLockExclusive(&lock);
    }
}

/* The latest answer. Never waits for a player. */
void widget_music(MediaTrack *out) {
    static BOOL started;
    if (!started) {
        started = TRUE;
        wake = CreateEventW(NULL, FALSE, TRUE, NULL);
        HANDLE thread = wake ? CreateThread(NULL, 0, follow_player, NULL, 0, NULL) : NULL;
        if (thread) CloseHandle(thread);
    }
    AcquireSRWLockShared(&lock);
    *out = shared;
    ReleaseSRWLockShared(&lock);
}

/* Copies the picture that goes with the latest `widget_music`. Returns 0 when it does not fit. */
int widget_cover(unsigned char *out, size_t room) {
    if (room < sizeof shared_cover) return 0;
    AcquireSRWLockShared(&lock);
    memcpy(out, shared_cover, sizeof shared_cover);
    ReleaseSRWLockShared(&lock);
    return 1;
}

/* 1 plays or pauses, 2 goes to the next song, 3 to the previous one. */
void widget_music_do(int what) {
    InterlockedExchange(&wanted, what);
    if (wake) SetEvent(wake);
}
