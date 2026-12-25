#define COBJMACROS
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include "../worker.h"
#include "../../shared/spectrum.h"

#define IDLE_MS 1000
#define WAKE_MS 900
#define RECHECK_MS 2000
#define STEP_MS 20
#define BUFFER_100NS 2000000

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
    LONG64 now = (LONG64)GetTickCount64();
    BOOL asleep = now - asked_at > WAKE_MS;
    InterlockedExchange64(&asked_at, now);
    start_worker(&sound_wake, FALSE, follow_sound);
    if (asleep && sound_wake) SetEvent(sound_wake);
    AcquireSRWLockShared(&sound_lock);
    *out = heard;
    ReleaseSRWLockShared(&sound_lock);
}
