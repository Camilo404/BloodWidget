#define COBJMACROS
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <math.h>

#define BANDS 32
#define SPAN 2048
#define TAU 6.2831853f
#define LOWEST_HZ 45.0f
#define PITCH_RANGE 300.0f
#define TREBLE_LIFT_DB 14.0f
#define SHOWN_DB 38.0f
#define IDLE_MS 1000
#define WAKE_MS 900
#define RECHECK_MS 2000
#define STEP_MS 20
#define BUFFER_100NS 2000000

#define TRACE 128
#define TRACE_STEP 8
#define QUIETEST 0.02f

typedef struct { float level[BANDS], peak[BANDS], wave[TRACE]; } MediaSound;

static const CLSID DEVICES_CLASS = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const IID DEVICES_ID = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const IID CLIENT_ID = { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const IID CAPTURE_ID = { 0xc8adbd64, 0xe71e, 0x48a0, { 0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17 } };

static SRWLOCK sound_lock = SRWLOCK_INIT;
static MediaSound heard;
static HANDLE sound_wake;
static volatile LONG64 asked_at;

typedef struct {
    IAudioClient *client;
    IAudioCaptureClient *capture;
    unsigned int channels, rate;
    WCHAR *id;
} Listener;

static float ring[SPAN];
static unsigned int ring_at;

typedef struct {
    unsigned int rate;
    unsigned int from[BANDS], to[BANDS];
    float window[SPAN], cosine[SPAN / 2], sine[SPAN / 2];
} Tables;

static Tables tables;

static void close_speakers(Listener *s) {
    if (s->client) IAudioClient_Stop(s->client);
    if (s->capture) IAudioCaptureClient_Release(s->capture);
    if (s->client) IAudioClient_Release(s->client);
    if (s->id) CoTaskMemFree(s->id);
    ZeroMemory(s, sizeof *s);
}

static BOOL open_speakers(IMMDeviceEnumerator *devices, Listener *s) {
    IMMDevice *device = NULL;
    WAVEFORMATEX *format = NULL;
    BOOL ok = FALSE;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eConsole, &device))) return FALSE;
    if (SUCCEEDED(IMMDevice_GetId(device, &s->id))
        && SUCCEEDED(IMMDevice_Activate(device, &CLIENT_ID, CLSCTX_ALL, NULL, (void **)&s->client))
        && SUCCEEDED(IAudioClient_GetMixFormat(s->client, &format))
        && format->wBitsPerSample == 32 && format->nChannels > 0
        && SUCCEEDED(IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, BUFFER_100NS, 0, format, NULL))
        && SUCCEEDED(IAudioClient_GetService(s->client, &CAPTURE_ID, (void **)&s->capture))) {
        s->channels = format->nChannels;
        s->rate = format->nSamplesPerSec;
        ok = SUCCEEDED(IAudioClient_Start(s->client));
    }
    if (format) CoTaskMemFree(format);
    IMMDevice_Release(device);
    if (!ok) close_speakers(s);
    return ok;
}

static BOOL speakers_changed(IMMDeviceEnumerator *devices, const Listener *s) {
    IMMDevice *device = NULL;
    WCHAR *id = NULL;
    BOOL changed = TRUE;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eConsole, &device))) return TRUE;
    if (SUCCEEDED(IMMDevice_GetId(device, &id))) {
        changed = wcscmp(id, s->id) != 0;
        CoTaskMemFree(id);
    }
    IMMDevice_Release(device);
    return changed;
}

static BOOL drain(Listener *s, unsigned int *arrived) {
    UINT32 waiting = 0;
    while (SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(s->capture, &waiting))) {
        BYTE *data;
        UINT32 frames;
        DWORD flags;
        if (!waiting) return TRUE;
        if (FAILED(IAudioCaptureClient_GetBuffer(s->capture, &data, &frames, &flags, NULL, NULL))) return FALSE;
        for (UINT32 i = 0; i < frames; i++) {
            float sum = 0.0f;
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
                for (unsigned int c = 0; c < s->channels; c++) sum += ((float *)data)[i * s->channels + c];
            ring[ring_at] = sum / (float)s->channels;
            ring_at = (ring_at + 1) & (SPAN - 1);
        }
        *arrived += frames;
        IAudioCaptureClient_ReleaseBuffer(s->capture, frames);
    }
    return FALSE;
}

static unsigned int bin_of(float hz, unsigned int rate) { return (unsigned int)(hz * SPAN / (float)rate + 0.5f); }

static float band_edge(int band) { return LOWEST_HZ * powf(PITCH_RANGE, (float)band / BANDS); }

static void prepare_tables(unsigned int rate) {
    if (tables.rate == rate) return;
    tables.rate = rate;
    for (unsigned int i = 0; i < SPAN; i++) tables.window[i] = 0.5f - 0.5f * cosf(TAU * (float)i / (SPAN - 1));
    for (unsigned int i = 0; i < SPAN / 2; i++) {
        float angle = -TAU * (float)i / SPAN;
        tables.cosine[i] = cosf(angle);
        tables.sine[i] = sinf(angle);
    }
    for (int b = 0; b < BANDS; b++) {
        unsigned int from = max(bin_of(band_edge(b), rate), 1);
        unsigned int to = max(bin_of(band_edge(b + 1), rate), from + 1);
        tables.from[b] = from;
        tables.to[b] = min(to, SPAN / 2);
    }
}

static void transform(float *re, float *im) {
    for (unsigned int i = 1, j = 0; i < SPAN; i++) {
        unsigned int bit = SPAN >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float a = re[i], b = im[i];
            re[i] = re[j], im[i] = im[j], re[j] = a, im[j] = b;
        }
    }
    for (unsigned int half = 1, stride = SPAN / 2; half < SPAN; half <<= 1, stride >>= 1) {
        for (unsigned int start = 0; start < SPAN; start += 2 * half) {
            for (unsigned int k = 0; k < half; k++) {
                unsigned int i = start + k, o = i + half;
                float c = tables.cosine[k * stride], s = tables.sine[k * stride];
                float a = re[o] * c - im[o] * s, b = re[o] * s + im[o] * c;
                re[o] = re[i] - a, im[o] = im[i] - b, re[i] += a, im[i] += b;
            }
        }
    }
}

static void measure(unsigned int rate, float *db) {
    static float re[SPAN], im[SPAN];
    prepare_tables(rate);
    for (unsigned int i = 0; i < SPAN; i++) re[i] = ring[(ring_at + i) & (SPAN - 1)] * tables.window[i];
    ZeroMemory(im, sizeof im);
    transform(re, im);
    for (int b = 0; b < BANDS; b++) {
        float most = 0.0f;
        for (unsigned int i = tables.from[b]; i < tables.to[b]; i++) most = fmaxf(most, re[i] * re[i] + im[i] * im[i]);
        db[b] = 10.0f * log10f(most / (SPAN * SPAN / 16.0f) + 1e-12f) + TREBLE_LIFT_DB * (float)b / BANDS;
    }
}

static float adapt_top(float top, const float *db, float dt) {
    float most = -90.0f;
    for (int b = 0; b < BANDS; b++) most = fmaxf(most, db[b]);
    return most > top ? top + (most - top) * 0.3f : fmaxf(top - 3.0f * dt, -55.0f);
}

#define HOLD_S 0.25f
#define GRAVITY 2.4f

static void move_bars(MediaSound *bars, float *air, const float *db, float top, float dt) {
    for (int b = 0; b < BANDS; b++) {
        float goal = db ? fminf(fmaxf((db[b] - top + SHOWN_DB) / SHOWN_DB, 0.0f), 1.0f) : 0.0f;
        float level = bars->level[b];
        bars->level[b] = goal > level ? level + (goal - level) * 0.6f : fmaxf(goal, level - 1.8f * dt);
        air[b] += dt;
        float peak = bars->peak[b] - GRAVITY * fmaxf(air[b] - HOLD_S, 0.0f) * dt;
        if (peak <= bars->level[b]) {
            peak = bars->level[b];
            air[b] = 0.0f;
        }
        bars->peak[b] = peak;
    }
}

static void trace(const float *sound, unsigned int at, float *loud, float *wave) {
    unsigned int from = SPAN - TRACE * TRACE_STEP;
    float most = QUIETEST;
    for (unsigned int i = from; i > 1; i--) {
        if (sound[(at + i - 1) & (SPAN - 1)] <= 0.0f && sound[(at + i) & (SPAN - 1)] > 0.0f) {
            from = i;
            break;
        }
    }
    for (unsigned int i = 0; i < TRACE; i++) {
        float sum = 0.0f;
        for (unsigned int k = 0; k < TRACE_STEP; k++) sum += sound[(at + from + i * TRACE_STEP + k) & (SPAN - 1)];
        wave[i] = sum / TRACE_STEP;
        most = fmaxf(most, fabsf(wave[i]));
    }
    *loud = most > *loud ? most : *loud + (most - *loud) * 0.03f;
    for (unsigned int i = 0; i < TRACE; i++) wave[i] = fminf(fmaxf(wave[i] / *loud, -1.0f), 1.0f);
}

static void publish(const MediaSound *now) {
    AcquireSRWLockExclusive(&sound_lock);
    heard = *now;
    ReleaseSRWLockExclusive(&sound_lock);
}

static DWORD WINAPI follow_sound(void *unused) {
    (void)unused;
    IMMDeviceEnumerator *devices = NULL;
    Listener speakers = { 0 };
    MediaSound now = { 0 };
    float air[BANDS] = { 0 };
    float top = -20.0f, loud = QUIETEST;
    ULONGLONG checked = 0, last = GetTickCount64();
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 0;
    if (FAILED(CoCreateInstance(&DEVICES_CLASS, NULL, CLSCTX_ALL, &DEVICES_ID, (void **)&devices))) return 0;
    for (;;) {
        ULONGLONG t = GetTickCount64();
        if ((LONG64)t - asked_at > IDLE_MS) {
            close_speakers(&speakers);
            ZeroMemory(&now, sizeof now);
            ZeroMemory(ring, sizeof ring);
            publish(&now);
            WaitForSingleObject(sound_wake, INFINITE);
            last = GetTickCount64();
            continue;
        }
        if (t - checked > RECHECK_MS) {
            checked = t;
            if (speakers.client && speakers_changed(devices, &speakers)) close_speakers(&speakers);
            if (!speakers.client) open_speakers(devices, &speakers);
        }
        unsigned int arrived = 0;
        if (speakers.client && !drain(&speakers, &arrived)) close_speakers(&speakers);
        float dt = (float)(t - last) / 1000.0f, db[BANDS];
        last = t;
        if (arrived) {
            measure(speakers.rate, db);
            top = adapt_top(top, db, dt);
            trace(ring, ring_at, &loud, now.wave);
        } else {
            for (int i = 0; i < TRACE; i++) now.wave[i] *= 0.8f;
        }
        move_bars(&now, air, arrived ? db : NULL, top, dt);
        publish(&now);
        Sleep(STEP_MS);
    }
}

void widget_sound(MediaSound *out) {
    static BOOL started;
    LONG64 now = (LONG64)GetTickCount64();
    BOOL asleep = now - asked_at > WAKE_MS;
    InterlockedExchange64(&asked_at, now);
    if (!started) {
        started = TRUE;
        sound_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        HANDLE thread = sound_wake ? CreateThread(NULL, 0, follow_sound, NULL, 0, NULL) : NULL;
        if (thread) CloseHandle(thread);
    }
    if (asleep && sound_wake) SetEvent(sound_wake);
    AcquireSRWLockShared(&sound_lock);
    *out = heard;
    ReleaseSRWLockShared(&sound_lock);
}
