#define COBJMACROS
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.media.control.h>
#include <windows.storage.streams.h>
#include "cover.h"
#include "../worker.h"
#include "../../shared/widget.h"

#define POLL_MS 1000
#define PATROL_MS 10000
#define HURRY_MS 150
#define FRESH_POLL_MS 250
#define FRESH_MS 3000
#define PATIENCE_MS 1500
#define EAGER_MS 8000
#define RESTART_100NS 20000000
#define SEEK_PARTS 10000
#define HURRIED_POLLS 10

enum { NEWS_SESSION = 1, NEWS_TRACK = 2, NEWS_STATE = 4, NEWS_TIME = 8 };

typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionManager Manager;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionManagerStatics ManagerStatics;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSession Session;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionMediaProperties Properties;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionPlaybackInfo Playback;
typedef __x_ABI_CWindows_CMedia_CControl_CGlobalSystemMediaTransportControlsSessionPlaybackStatus PlaybackStatus;
typedef __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionTimelineProperties Timeline;
typedef __FIVectorView_1_Windows__CMedia__CControl__CGlobalSystemMediaTransportControlsSession Sessions;
typedef __FIAsyncOperation_1_Windows__CMedia__CControl__CGlobalSystemMediaTransportControlsSessionManager ManagerOp;
typedef __FIAsyncOperation_1_Windows__CMedia__CControl__CGlobalSystemMediaTransportControlsSessionMediaProperties PropertiesOp;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference StreamReference;
typedef __FIAsyncOperation_1_Windows__CStorage__CStreams__CIRandomAccessStreamWithContentType StreamOp;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamWithContentType PictureStream;

static const IID STATICS_ID = { 0x2050c4ee, 0x11a0, 0x57de, { 0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45 } };
static const IID STREAM_ID = { 0x0000000c, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID ASYNC_ID = { 0x00000036, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };

static HRESULT (WINAPI *ro_init)(RO_INIT_TYPE);
static HRESULT (WINAPI *ro_factory)(HSTRING, REFIID, void **);
static HRESULT (WINAPI *hs_create)(const WCHAR *, UINT32, HSTRING *);
static HRESULT (WINAPI *hs_delete)(HSTRING);
static const WCHAR *(WINAPI *hs_text)(HSTRING, UINT32 *);

static HRESULT (WINAPI *stream_over)(IUnknown *, REFIID, void **);

typedef struct { INT64 start, whole, done, said; } Progress;

static SRWLOCK lock = SRWLOCK_INIT;
static MediaTrack shared;
static Progress shared_progress;
static unsigned char shared_cover[COVER_W * COVER_H * 4];
static LargeCover shared_large;
static HANDLE wake;
static volatile LONG wanted, news, seek_to;
static ULONGLONG changed_at;

typedef struct Ear Ear;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(Ear *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(Ear *);
    ULONG (STDMETHODCALLTYPE *Release)(Ear *);
    HRESULT (STDMETHODCALLTYPE *Invoke)(Ear *, void *, void *);
} EarTable;
struct Ear { const EarTable *table; IID id; LONG what; };

static const IID UNKNOWN_ID = { 0, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID AGILE_ID = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };

static HRESULT STDMETHODCALLTYPE ear_query(Ear *ear, REFIID id, void **out) {
    BOOL known = IsEqualIID(id, &UNKNOWN_ID) || IsEqualIID(id, &AGILE_ID) || IsEqualIID(id, &ear->id);
    *out = known ? ear : NULL;
    return known ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ear_count(Ear *ear) {
    (void)ear;
    return 1;
}

static HRESULT STDMETHODCALLTYPE ear_hears(Ear *ear, void *sender, void *args) {
    (void)sender, (void)args;
    InterlockedOr(&news, ear->what);
    SetEvent(wake);
    return S_OK;
}

static const EarTable EAR_TABLE = { ear_query, ear_count, ear_count, ear_hears };
static Ear session_ear = { &EAR_TABLE, { 0x228bd0ed, 0x1fa2, 0x5e9b, { 0xa6, 0xec, 0x42, 0x56, 0x61, 0x73, 0x10, 0x3b } }, NEWS_SESSION };
static Ear track_ear = { &EAR_TABLE, { 0x0f2ce2b7, 0xafa7, 0x5ed0, { 0x8c, 0xb6, 0x8c, 0x40, 0xcf, 0x9b, 0x3a, 0x5f } }, NEWS_TRACK };
static Ear state_ear = { &EAR_TABLE, { 0x2bdf1426, 0xd41f, 0x5896, { 0x89, 0x7f, 0xef, 0xc0, 0xb0, 0xfa, 0x73, 0x92 } }, NEWS_STATE };
static Ear time_ear = { &EAR_TABLE, { 0xe8bf62af, 0xfac1, 0x5fff, { 0x90, 0x53, 0x0b, 0xf1, 0x91, 0xae, 0x77, 0x7e } }, NEWS_TIME };

typedef struct {
    Manager *manager;
    Session *session;
    BOOL hears_manager, hears_session, rivals;
    EventRegistrationToken track, state, time;
} Followed;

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

static BOOL read_cover(Properties *p, Cover *out, LargeCover *large) {
    StreamReference *ref = NULL;
    StreamOp *op = NULL;
    PictureStream *picture = NULL;
    IStream *stream = NULL;
    BOOL ok = FALSE;
    out->w = out->h = large->w = 0;
    if (!stream_over || FAILED(p->lpVtbl->get_Thumbnail(p, &ref)) || !ref) return FALSE;
    if (SUCCEEDED(ref->lpVtbl->OpenReadAsync(ref, &op)) && op) {
        if (finish(op) && SUCCEEDED(op->lpVtbl->GetResults(op, &picture)) && picture) {
            if (SUCCEEDED(stream_over((IUnknown *)picture, &STREAM_ID, (void **)&stream))) {
                ok = cover_decode(stream, out, large);
                IStream_Release(stream);
            }
            picture->lpVtbl->Release(picture);
        }
        op->lpVtbl->Release(op);
    }
    ref->lpVtbl->Release(ref);
    if (!ok) out->w = out->h = large->w = 0;
    return ok;
}

static void share(const MediaTrack *now) {
    AcquireSRWLockExclusive(&lock);
    shared = *now;
    ReleaseSRWLockExclusive(&lock);
}

static void follow_cover(Properties *p, MediaTrack *now, BOOL told) {
    static Cover fresh, shown;
    static LargeCover large;
    static unsigned int number, accent;
    static MediaTrack last;
    static ULONGLONG looked_at;
    ULONGLONG at = GetTickCount64();
    BOOL renamed = now->title_len != last.title_len || memcmp(now->title, last.title, sizeof last.title)
                || now->artist_len != last.artist_len || memcmp(now->artist, last.artist, sizeof last.artist);
    last = *now;
    if (renamed) {
        changed_at = at;
        now->cover = number;
        now->cover_w = shown.w;
        now->cover_h = shown.h;
        now->accent = accent;
        share(now);
    }
    if (at - changed_at < EAGER_MS || (!told && at - looked_at >= PATROL_MS)) {
        looked_at = at;
        BOOL found = read_cover(p, &fresh, &large);
        if ((found || at - changed_at >= PATIENCE_MS)
            && (fresh.w != shown.w || memcmp(fresh.pixels, shown.pixels, fresh.w * fresh.h * 4))) {
            shown = fresh;
            accent = cover_accent(&shown);
            AcquireSRWLockExclusive(&lock);
            memcpy(shared_cover, shown.pixels, sizeof shared_cover);
            shared_large = large;
            ReleaseSRWLockExclusive(&lock);
            number++;
        }
    }
    now->cover = number;
    now->cover_w = shown.w;
    now->cover_h = shown.h;
    now->accent = accent;
}

static void read_names(Session *session, MediaTrack *out, BOOL told) {
    PropertiesOp *op = NULL;
    Properties *p = NULL;
    HSTRING text = NULL;
    if (FAILED(session->lpVtbl->TryGetMediaPropertiesAsync(session, &op)) || !op) return;
    if (finish(op) && SUCCEEDED(op->lpVtbl->GetResults(op, &p)) && p) {
        if (SUCCEEDED(p->lpVtbl->get_Title(p, &text))) out->title_len = utf8(text, out->title, sizeof out->title);
        text = NULL;
        if (SUCCEEDED(p->lpVtbl->get_Artist(p, &text))) out->artist_len = utf8(text, out->artist, sizeof out->artist);
        follow_cover(p, out, told);
        p->lpVtbl->Release(p);
    }
    op->lpVtbl->Release(op);
}

static Progress read_progress(Session *session) {
    Timeline *t = NULL;
    struct __x_ABI_CWindows_CFoundation_CTimeSpan start = { 0 }, end = { 0 }, at = { 0 };
    struct __x_ABI_CWindows_CFoundation_CDateTime said = { 0 };
    if (FAILED(session->lpVtbl->GetTimelineProperties(session, &t)) || !t) return (Progress){ 0 };
    t->lpVtbl->get_StartTime(t, &start);
    t->lpVtbl->get_EndTime(t, &end);
    t->lpVtbl->get_Position(t, &at);
    t->lpVtbl->get_LastUpdatedTime(t, &said);
    t->lpVtbl->Release(t);
    return (Progress){ start.Duration, end.Duration - start.Duration, at.Duration - start.Duration, said.UniversalTime };
}

static INT64 time_now(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (INT64)(((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
}

static Progress newest(Progress told, Progress sought) {
    return sought.whole == told.whole && sought.start == told.start && sought.said > told.said ? sought : told;
}

static float progress_now(Progress p, BOOL playing) {
    if (p.whole <= 0) return -1.0f;
    INT64 since = time_now() - p.said;
    if (playing && p.said > 0 && since > 0) p.done += since;
    return p.done <= 0 ? 0.0f : p.done >= p.whole ? 1.0f : (float)((double)p.done / (double)p.whole);
}

static Progress seek(Session *session) {
    __FIAsyncOperation_1_boolean *op = NULL;
    boolean accepted = FALSE;
    Progress p = read_progress(session);
    if (p.whole <= 0) return (Progress){ 0 };
    p.done = p.whole / SEEK_PARTS * InterlockedOr(&seek_to, 0);
    if (SUCCEEDED(session->lpVtbl->TryChangePlaybackPositionAsync(session, p.start + p.done, &op)) && op) {
        if (finish(op)) op->lpVtbl->GetResults(op, &accepted);
        op->lpVtbl->Release(op);
    }
    p.said = time_now();
    return accepted ? p : (Progress){ 0 };
}

static void obey(Session *session, LONG what) {
    __FIAsyncOperation_1_boolean *op = NULL;
    HRESULT hr = what == ORDER_PLAY_PAUSE ? session->lpVtbl->TryTogglePlayPauseAsync(session, &op)
               : what == ORDER_NEXT ? session->lpVtbl->TrySkipNextAsync(session, &op)
               : session->lpVtbl->TrySkipPreviousAsync(session, &op);
    if (SUCCEEDED(hr) && op) {
        finish(op);
        op->lpVtbl->Release(op);
    }
}

static BOOL load_runtime(void) {
    HMODULE runtime = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE shell = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!runtime) return FALSE;
    *(FARPROC *)&ro_init = GetProcAddress(runtime, "RoInitialize");
    *(FARPROC *)&ro_factory = GetProcAddress(runtime, "RoGetActivationFactory");
    *(FARPROC *)&hs_create = GetProcAddress(runtime, "WindowsCreateString");
    *(FARPROC *)&hs_delete = GetProcAddress(runtime, "WindowsDeleteString");
    *(FARPROC *)&hs_text = GetProcAddress(runtime, "WindowsGetStringRawBuffer");
    if (shell) *(FARPROC *)&stream_over = GetProcAddress(shell, "CreateStreamOverRandomAccessStream");
    return ro_init && ro_factory && hs_create && hs_delete && hs_text && SUCCEEDED(ro_init(RO_INIT_MULTITHREADED));
}

static int read_state(Session *session, int changing, unsigned int *can_seek) {
    Playback *info = NULL;
    PlaybackStatus status = GlobalSystemMediaTransportControlsSessionPlaybackStatus_Closed;
    if (SUCCEEDED(session->lpVtbl->GetPlaybackInfo(session, &info)) && info) {
        __x_ABI_CWindows_CMedia_CControl_CIGlobalSystemMediaTransportControlsSessionPlaybackControls *controls = NULL;
        boolean allowed = FALSE;
        info->lpVtbl->get_PlaybackStatus(info, &status);
        if (SUCCEEDED(info->lpVtbl->get_Controls(info, &controls)) && controls) {
            controls->lpVtbl->get_IsPlaybackPositionEnabled(controls, &allowed);
            controls->lpVtbl->Release(controls);
        }
        *can_seek = allowed != FALSE;
        info->lpVtbl->Release(info);
    }
    switch (status) {
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus_Closed: return TRACK_NONE;
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus_Changing: return changing;
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus_Playing: return TRACK_PLAYING;
    default: return TRACK_PAUSED;
    }
}

static void leave_session(Followed *f) {
    if (!f->session) return;
    if (f->track.value) f->session->lpVtbl->remove_MediaPropertiesChanged(f->session, f->track);
    if (f->state.value) f->session->lpVtbl->remove_PlaybackInfoChanged(f->session, f->state);
    if (f->time.value) f->session->lpVtbl->remove_TimelinePropertiesChanged(f->session, f->time);
    f->session->lpVtbl->Release(f->session);
    f->track.value = f->state.value = f->time.value = 0;
    f->session = NULL;
    f->hears_session = FALSE;
}

static void join_session(Followed *f, Session *session) {
    leave_session(f);
    f->session = session;
    changed_at = GetTickCount64();
    if (!session) return;
    BOOL track = SUCCEEDED(session->lpVtbl->add_MediaPropertiesChanged(session, (void *)&track_ear, &f->track));
    BOOL state = SUCCEEDED(session->lpVtbl->add_PlaybackInfoChanged(session, (void *)&state_ear, &f->state));
    BOOL time = SUCCEEDED(session->lpVtbl->add_TimelinePropertiesChanged(session, (void *)&time_ear, &f->time));
    f->hears_session = track && state && time;
}

static BOOL same_app(Session *a, Session *b) {
    if (!a || !b || a == b) return a == b;
    HSTRING of_a = NULL, of_b = NULL;
    BOOL same = SUCCEEDED(a->lpVtbl->get_SourceAppUserModelId(a, &of_a)) && SUCCEEDED(b->lpVtbl->get_SourceAppUserModelId(b, &of_b))
             && !wcscmp(hs_text(of_a, NULL), hs_text(of_b, NULL));
    hs_delete(of_a);
    hs_delete(of_b);
    return same;
}

static int state_of(Session *session) {
    unsigned int can_seek = 0;
    return read_state(session, TRACK_PAUSED, &can_seek);
}

static int worth(Session *session, const Followed *f, Session *current) {
    unsigned int can_seek = 0;
    BOOL followed = same_app(session, f->session);
    int state = read_state(session, followed ? shared.state : TRACK_PAUSED, &can_seek);
    return 4 * state + 2 * followed + same_app(session, current);
}

static Session *best_session(Followed *f, Session *current) {
    Sessions *all = NULL;
    unsigned int count = 0;
    Session *best = current;
    int most = current ? worth(current, f, current) : -1;
    f->rivals = FALSE;
    if (FAILED(f->manager->lpVtbl->GetSessions(f->manager, &all)) || !all) return current;
    all->lpVtbl->get_Size(all, &count);
    f->rivals = count > 1;
    for (unsigned int i = 0; i < count; i++) {
        Session *one = NULL;
        if (FAILED(all->lpVtbl->GetAt(all, i, &one)) || !one) continue;
        int value = worth(one, f, current);
        if (value > most) {
            if (best) best->lpVtbl->Release(best);
            best = one;
            most = value;
        } else one->lpVtbl->Release(one);
    }
    all->lpVtbl->Release(all);
    return best;
}

static void find_session(Followed *f) {
    Session *session = NULL;
    if (!f->manager) {
        EventRegistrationToken token;
        f->manager = open_manager();
        if (!f->manager) return;
        f->hears_manager = SUCCEEDED(f->manager->lpVtbl->add_CurrentSessionChanged(f->manager, (void *)&session_ear, &token));
    }
    if (FAILED(f->manager->lpVtbl->GetCurrentSession(f->manager, &session))) {
        leave_session(f);
        f->manager->lpVtbl->Release(f->manager);
        f->manager = NULL;
        f->hears_manager = FALSE;
        return;
    }
    session = best_session(f, session);
    if (!same_app(session, f->session) || (session && state_of(session) != state_of(f->session))) join_session(f, session);
    else if (session) session->lpVtbl->Release(session);
}

static DWORD next_look(BOOL told, int state, int hurry) {
    ULONGLONG age = GetTickCount64() - changed_at;
    if (hurry > 0) return HURRY_MS;
    if (state != TRACK_NONE && age < FRESH_MS) return FRESH_POLL_MS;
    return told && (state == TRACK_NONE || age >= EAGER_MS) ? PATROL_MS : POLL_MS;
}

static DWORD WINAPI follow_player(void *unused) {
    (void)unused;
    if (!load_runtime()) return 0;
    Followed f = { 0 };
    MediaTrack now = { 0 };
    Progress sought = { 0 }, last = { 0 };
    ULONGLONG read_at = 0;
    for (int hurry = 0;;) {
        BOOL told = f.hears_manager && (!f.session || f.hears_session) && (!f.rivals || now.state == TRACK_PLAYING);
        DWORD wait = next_look(told, now.state, hurry);
        BOOL woken = WaitForSingleObject(wake, wait) == WAIT_OBJECT_0;
        if (hurry > 0) hurry--;
        LONG what = InterlockedExchange(&wanted, 0), heard = InterlockedExchange(&news, 0);
        if (!woken || !f.manager || (heard & (NEWS_SESSION | NEWS_STATE))) find_session(&f);
        if (heard & NEWS_TRACK) changed_at = GetTickCount64();
        if (f.session && what) {
            if (what == ORDER_SEEK) sought = seek(f.session);
            else obey(f.session, what);
            hurry = HURRIED_POLLS;
        }
        if (!f.session || what || heard != NEWS_TIME || GetTickCount64() - read_at >= wait) {
            read_at = GetTickCount64();
            ZeroMemory(&now, sizeof now);
            if (f.session) now.state = read_state(f.session, shared.state, &now.can_seek);
            if (now.state != TRACK_NONE) read_names(f.session, &now, told);
        }
        Progress progress = { 0 };
        if (now.state != TRACK_NONE) progress = newest(read_progress(f.session), sought);
        if (progress.done + RESTART_100NS < last.done) changed_at = GetTickCount64();
        last = progress;
        AcquireSRWLockExclusive(&lock);
        shared = now;
        shared_progress = progress;
        ReleaseSRWLockExclusive(&lock);
    }
}

void widget_music(MediaTrack *out) {
    start_worker(&wake, TRUE, follow_player);
    AcquireSRWLockShared(&lock);
    *out = shared;
    Progress progress = shared_progress;
    ReleaseSRWLockShared(&lock);
    out->progress = progress_now(progress, out->state == TRACK_PLAYING);
    out->seconds = progress.whole > 0 ? (float)((double)progress.whole / 1e7) : 0.0f;
}

int widget_cover(unsigned char *out, size_t room) {
    if (room < sizeof shared_cover) return 0;
    AcquireSRWLockShared(&lock);
    memcpy(out, shared_cover, sizeof shared_cover);
    ReleaseSRWLockShared(&lock);
    return 1;
}

int widget_large_cover(unsigned char *out, size_t room) {
    if (room < sizeof shared_large.pixels) return 0;
    AcquireSRWLockShared(&lock);
    int w = (int)shared_large.w;
    if (w) memcpy(out, shared_large.pixels, (size_t)w * LARGE_H * 4);
    ReleaseSRWLockShared(&lock);
    return w;
}

void widget_seek(float part) {
    InterlockedExchange(&seek_to, (LONG)(min(max(part, 0.0f), 1.0f) * SEEK_PARTS));
    InterlockedExchange(&wanted, ORDER_SEEK);
    if (wake) SetEvent(wake);
}

void widget_music_do(int what) {
    InterlockedExchange(&wanted, what);
    if (wake) SetEvent(wake);
}
