/* How loud each pitch of what the computer plays is, for the bars next to the cover. It listens to the
   speakers' own signal, never to a microphone, and keeps nothing but the latest heights. */
#define COBJMACROS
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <math.h>

#define BANDS 32
#define SPAN 2048 /* samples looked at together: about 43 ms */

/* Heights from 0 to 1, low pitches first. `peak` is the highest lately, falling slowly. */
typedef struct { float level[BANDS], peak[BANDS]; } MediaSound;

static const CLSID DEVICES_CLASS = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const IID DEVICES_ID = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const IID CLIENT_ID = { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const IID CAPTURE_ID = { 0xc8adbd64, 0xe71e, 0x48a0, { 0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17 } };

static SRWLOCK sound_lock = SRWLOCK_INIT;
static MediaSound heard;
static HANDLE sound_wake;
static volatile LONG64 asked_at; /* when the bars were last wanted */

typedef struct {
    IAudioClient *client;
    IAudioCaptureClient *capture;
    unsigned int channels, rate;
    WCHAR *id; /* the speakers it listens to */
} Listener;

static float ring[SPAN];
static unsigned int ring_at;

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
        && format->wBitsPerSample == 32 && format->nChannels > 0 /* Windows mixes in 32-bit floats */
        && SUCCEEDED(IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000, 0, format, NULL))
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

/* Whether the sound now goes to other speakers, such as headphones just plugged in. */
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

/* Moves what arrived into the ring, as one channel. FALSE when the speakers are gone. */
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
            ring_at = (ring_at + 1) % SPAN;
        }
        *arrived += frames;
        IAudioCaptureClient_ReleaseBuffer(s->capture, frames);
    }
    return FALSE;
}

/* In-place Fourier transform. */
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
    for (unsigned int len = 2; len <= SPAN; len <<= 1) {
        float turn = -6.2831853f / (float)len;
        for (unsigned int k = 0; k < len / 2; k++) {
            float c = cosf(turn * (float)k), s = sinf(turn * (float)k);
            for (unsigned int i = k; i < SPAN; i += len) {
                unsigned int o = i + len / 2;
                float a = re[o] * c - im[o] * s, b = re[o] * s + im[o] * c;
                re[o] = re[i] - a, im[o] = im[i] - b, re[i] += a, im[i] += b;
            }
        }
    }
}

/* The loudest part of each band in decibels, high pitches lifted since music has less of them. */
static void measure(unsigned int rate, float *db) {
    static float re[SPAN], im[SPAN];
    for (unsigned int i = 0; i < SPAN; i++) {
        re[i] = ring[(ring_at + i) % SPAN] * (0.5f - 0.5f * cosf(6.2831853f * (float)i / (SPAN - 1)));
        im[i] = 0.0f;
    }
    transform(re, im);
    for (int b = 0; b < BANDS; b++) {
        float low = 45.0f * powf(300.0f, (float)b / BANDS), high = 45.0f * powf(300.0f, (float)(b + 1) / BANDS);
        unsigned int from = (unsigned int)(low * SPAN / (float)rate + 0.5f), to = (unsigned int)(high * SPAN / (float)rate + 0.5f);
        float most = 0.0f;
        if (from < 1) from = 1;
        if (to <= from) to = from + 1;
        for (unsigned int i = from; i < to && i < SPAN / 2; i++) most = fmaxf(most, re[i] * re[i] + im[i] * im[i]);
        db[b] = 10.0f * log10f(most / (SPAN * SPAN / 16.0f) + 1e-12f) + 14.0f * (float)b / BANDS;
    }
}

static DWORD WINAPI follow_sound(void *unused) {
    (void)unused;
    IMMDeviceEnumerator *devices = NULL;
    Listener speakers = { 0 };
    MediaSound now = { 0 };
    float top = -20.0f; /* the loudest lately: quiet music fills the bars too */
    ULONGLONG checked = 0, last = GetTickCount64();
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 0;
    if (FAILED(CoCreateInstance(&DEVICES_CLASS, NULL, CLSCTX_ALL, &DEVICES_ID, (void **)&devices))) return 0;
    for (;;) {
        ULONGLONG t = GetTickCount64();
        if ((LONG64)t - asked_at > 1000) {
            /* Nobody is looking: let go of the speakers until somebody is. */
            close_speakers(&speakers);
            ZeroMemory(&now, sizeof now);
            ZeroMemory(ring, sizeof ring);
            AcquireSRWLockExclusive(&sound_lock);
            heard = now;
            ReleaseSRWLockExclusive(&sound_lock);
            WaitForSingleObject(sound_wake, INFINITE);
            last = GetTickCount64();
            continue;
        }
        if (t - checked > 2000) {
            checked = t;
            if (speakers.client && speakers_changed(devices, &speakers)) close_speakers(&speakers);
            if (!speakers.client) open_speakers(devices, &speakers);
        }
        unsigned int arrived = 0;
        if (speakers.client && !drain(&speakers, &arrived)) close_speakers(&speakers);
        float dt = (float)(t - last) / 1000.0f, db[BANDS];
        last = t;
        if (arrived) {
            float most = -90.0f;
            measure(speakers.rate, db);
            for (int b = 0; b < BANDS; b++) most = fmaxf(most, db[b]);
            top = most > top ? top + (most - top) * 0.3f : fmaxf(top - 3.0f * dt, -55.0f);
        }
        for (int b = 0; b < BANDS; b++) {
            float goal = arrived ? fminf(fmaxf((db[b] - top + 38.0f) / 38.0f, 0.0f), 1.0f) : 0.0f;
            /* Up at once, down with some weight. No news for a moment is not yet silence. */
            now.level[b] = goal > now.level[b] ? now.level[b] + (goal - now.level[b]) * 0.6f : fmaxf(goal, now.level[b] - 1.8f * dt);
            now.peak[b] = fmaxf(now.level[b], now.peak[b] - 0.5f * dt);
        }
        AcquireSRWLockExclusive(&sound_lock);
        heard = now;
        ReleaseSRWLockExclusive(&sound_lock);
        Sleep(20);
    }
}

/* The latest heights. Listening lasts while this keeps being called. */
void widget_sound(MediaSound *out) {
    static BOOL started;
    LONG64 now = (LONG64)GetTickCount64();
    BOOL asleep = now - asked_at > 900;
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
