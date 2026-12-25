#include "../shared/spectrum.h"
#include "idle.h"
#include <pthread.h>
#include <pulse/pulseaudio.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <unistd.h>

#define RATE 48000
#define IDLE_MS 1000.0
#define RETRY_MS 2000.0
#define STEP_US 20000
#define FIRST_WAIT_US 300000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static MediaSound heard;
static double asked_at = -1e9;

static pa_threaded_mainloop *loop;
static pa_context *server;
static pa_stream *speakers;
static unsigned int arrived;

static void server_changed(pa_context *c, void *unused) {
    (void)c, (void)unused;
    pa_threaded_mainloop_signal(loop, 0);
}

/* The callers of these hold the lock of the loop. */
static void leave_speakers(void) {
    if (!speakers) return;
    pa_stream_set_read_callback(speakers, NULL, NULL);
    pa_stream_disconnect(speakers);
    pa_stream_unref(speakers);
    speakers = NULL;
}

static bool reach_server(void) {
    static double tried = -1e9;
    pa_context_state_t state = server ? pa_context_get_state(server) : PA_CONTEXT_FAILED;
    if (PA_CONTEXT_IS_GOOD(state)) return state == PA_CONTEXT_READY;
    if (now_ms() - tried < RETRY_MS) return false;
    tried = now_ms();
    leave_speakers();
    if (server) pa_context_unref(server);
    server = pa_context_new(pa_threaded_mainloop_get_api(loop), "BloodWidget");
    if (!server) return false;
    pa_context_set_state_callback(server, server_changed, NULL);
    pa_context_connect(server, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL);
    return false;
}

static void sound_came(pa_stream *s, size_t bytes, void *unused) {
    (void)unused;
    const void *data;
    while (pa_stream_readable_size(s) > 0 && pa_stream_peek(s, &data, &bytes) >= 0 && bytes) {
        size_t count = bytes / sizeof(float);
        for (size_t i = 0; i < count; i++) {
            float one = 0.0f;
            if (data) memcpy(&one, (const float *)data + i, sizeof one);
            ring[ring_at] = one;
            ring_at = (ring_at + 1) & (SPAN - 1);
        }
        arrived += (unsigned int)count;
        pa_stream_drop(s);
    }
}

static void hear_speakers(void) {
    static double tried = -1e9;
    if (speakers && PA_STREAM_IS_GOOD(pa_stream_get_state(speakers))) return;
    if (!reach_server() || now_ms() - tried < RETRY_MS) return;
    tried = now_ms();
    leave_speakers();
    pa_sample_spec form = { .format = PA_SAMPLE_FLOAT32NE, .rate = RATE, .channels = 1 };
    pa_buffer_attr size = { .maxlength = (uint32_t)-1, .fragsize = RATE / 50 * sizeof(float) };
    speakers = pa_stream_new(server, "Speakers", &form, NULL);
    if (!speakers) return;
    pa_stream_set_read_callback(speakers, sound_came, NULL);
    if (pa_stream_connect_record(speakers, "@DEFAULT_MONITOR@", &size, PA_STREAM_ADJUST_LATENCY) < 0) leave_speakers();
}

static bool start_loop(void) {
    static bool tried;
    if (tried) return loop != NULL;
    tried = true;
    loop = pa_threaded_mainloop_new();
    if (loop && pa_threaded_mainloop_start(loop) < 0) {
        pa_threaded_mainloop_free(loop);
        loop = NULL;
    }
    return loop != NULL;
}

static void *follow_sound(void *unused) {
    (void)unused;
    MediaSound now = { 0 };
    float air[BANDS] = { 0 }, db[BANDS], top = -20.0f, loud = QUIETEST;
    double last = now_ms();
    for (;;) {
        pthread_mutex_lock(&lock);
        if (now_ms() - asked_at > IDLE_MS) {
            memset(&now, 0, sizeof now);
            heard = now;
            pthread_mutex_unlock(&lock);
            pa_threaded_mainloop_lock(loop);
            leave_speakers();
            memset(ring, 0, sizeof ring);
            pa_threaded_mainloop_unlock(loop);
            pthread_mutex_lock(&lock);
            while (now_ms() - asked_at > IDLE_MS) pthread_cond_wait(&wake, &lock);
            last = now_ms();
        }
        pthread_mutex_unlock(&lock);
        double t = now_ms();
        float dt = (float)(t - last) / 1000.0f;
        last = t;
        pa_threaded_mainloop_lock(loop);
        hear_speakers();
        bool some = arrived > 0;
        arrived = 0;
        if (some) {
            measure(RATE, db);
            trace(ring, ring_at, &loud, now.wave);
        }
        pa_threaded_mainloop_unlock(loop);
        if (some) top = adapt_top(top, db, dt);
        else for (int i = 0; i < TRACE; i++) now.wave[i] *= 0.8f;
        move_bars(&now, air, some ? db : NULL, top, dt);
        pthread_mutex_lock(&lock);
        heard = now;
        pthread_mutex_unlock(&lock);
        usleep(STEP_US);
    }
    return NULL;
}

void widget_sound(MediaSound *out) {
    static bool started;
    memset(out, 0, sizeof *out);
    if (!start_loop()) return;
    pthread_mutex_lock(&lock);
    asked_at = now_ms();
    if (!started) {
        pthread_t thread;
        started = !pthread_create(&thread, NULL, follow_sound, NULL);
        if (started) pthread_detach(thread);
    }
    *out = heard;
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
}

typedef struct { bool known; pa_cvolume now; } Loudness;

static void loudness_told(pa_context *c, const pa_sink_info *sink, int end, void *to) {
    (void)c;
    if (!end && sink) *(Loudness *)to = (Loudness){ true, sink->volume };
    if (end) pa_threaded_mainloop_signal(loop, 0);
}

static void finish(pa_operation *op) {
    if (!op) return;
    while (pa_operation_get_state(op) == PA_OPERATION_RUNNING && PA_CONTEXT_IS_GOOD(pa_context_get_state(server))) pa_threaded_mainloop_wait(loop);
    pa_operation_unref(op);
}

float widget_volume(float by) {
    float level = -1.0f;
    if (!start_loop()) return level;
    pa_threaded_mainloop_lock(loop);
    for (int waited = 0; !reach_server() && waited < FIRST_WAIT_US; waited += STEP_US / 4) {
        pa_threaded_mainloop_unlock(loop);
        usleep(STEP_US / 4);
        pa_threaded_mainloop_lock(loop);
    }
    Loudness loudness = { 0 };
    if (reach_server()) finish(pa_context_get_sink_info_by_name(server, "@DEFAULT_SINK@", loudness_told, &loudness));
    if (loudness.known) {
        level = (float)pa_cvolume_max(&loudness.now) / (float)PA_VOLUME_NORM;
        if (by != 0.0f) {
            float goal = fminf(fmaxf(level + by, 0.0f), fmaxf(1.0f, by < 0.0f ? level : 1.0f));
            pa_cvolume wanted = loudness.now;
            if (pa_cvolume_max(&wanted) == PA_VOLUME_MUTED) pa_cvolume_set(&wanted, wanted.channels, PA_VOLUME_MUTED);
            pa_cvolume_scale(&wanted, (pa_volume_t)lroundf(goal * (float)PA_VOLUME_NORM));
            pa_operation *set = pa_context_set_sink_volume_by_name(server, "@DEFAULT_SINK@", &wanted, NULL, NULL);
            if (set) { pa_operation_unref(set); level = goal; }
            pa_operation *open = by > 0.0f ? pa_context_set_sink_mute_by_name(server, "@DEFAULT_SINK@", 0, NULL, NULL) : NULL;
            if (open) pa_operation_unref(open);
        }
    }
    pa_threaded_mainloop_unlock(loop);
    return level;
}
