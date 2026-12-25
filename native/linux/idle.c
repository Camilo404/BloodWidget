#include "idle.h"
#include "protocols/ext-idle-notify-v1-client-protocol.h"
#include "protocols/ext-idle-notify-v1-protocol.c"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>

#define NOTICED_MS 1000
#define RETRY_S 30

static _Atomic double still_since = -1.0;
static double kept_ms;

double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

static void went_still(void *data, struct ext_idle_notification_v1 *n) {
    (void)data, (void)n;
    atomic_store(&still_since, now_ms() - NOTICED_MS);
}

static void came_back(void *data, struct ext_idle_notification_v1 *n) {
    (void)data, (void)n;
    atomic_store(&still_since, -1.0);
}

static const struct ext_idle_notification_v1_listener NOTICES = { .idled = went_still, .resumed = came_back };

typedef struct { struct wl_seat *seat; struct ext_idle_notifier_v1 *notifier; } Found;

static void found(void *data, struct wl_registry *r, uint32_t name, const char *what, uint32_t version) {
    (void)version;
    Found *f = data;
    if (!f->seat && !strcmp(what, wl_seat_interface.name)) f->seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
    if (!f->notifier && !strcmp(what, ext_idle_notifier_v1_interface.name)) f->notifier = wl_registry_bind(r, name, &ext_idle_notifier_v1_interface, 1);
}

static void lost(void *data, struct wl_registry *r, uint32_t name) { (void)data, (void)r, (void)name; }

static const struct wl_registry_listener GLOBALS = { .global = found, .global_remove = lost };

/* GNOME has no such notices: it answers questions. Its flag 8 is a program that keeps the session awake, such as a video. */
static void ask_gnome(void) {
    sd_bus *bus = NULL;
    if (sd_bus_open_user(&bus) < 0) return;
    for (;;) {
        sd_bus_message *m = NULL, *held = NULL;
        uint64_t idle = 0;
        int awake = 0;
        bool ok = sd_bus_call_method(bus, "org.gnome.Mutter.IdleMonitor", "/org/gnome/Mutter/IdleMonitor/Core", "org.gnome.Mutter.IdleMonitor", "GetIdletime", NULL, &m, "") >= 0
            && sd_bus_message_read(m, "t", &idle) >= 0;
        if (ok && sd_bus_call_method(bus, "org.gnome.SessionManager", "/org/gnome/SessionManager", "org.gnome.SessionManager", "IsInhibited", NULL, &held, "u", 8u) >= 0)
            sd_bus_message_read(held, "b", &awake);
        sd_bus_message_unref(m);
        sd_bus_message_unref(held);
        if (!ok) break;
        if (awake) kept_ms = now_ms();
        double since = now_ms() - (double)idle;
        atomic_store(&still_since, idle < NOTICED_MS || awake ? -1.0 : since > kept_ms ? since : kept_ms);
        sleep(1);
    }
    sd_bus_flush_close_unref(bus);
}

static void *follow_idle(void *unused) {
    (void)unused;
    for (;;) {
        Found f = { 0 };
        struct wl_display *display = wl_display_connect(NULL);
        if (display) {
            struct wl_registry *registry = wl_display_get_registry(display);
            wl_registry_add_listener(registry, &GLOBALS, &f);
            wl_display_roundtrip(display);
            if (f.seat && f.notifier) {
                struct ext_idle_notification_v1 *n = ext_idle_notifier_v1_get_idle_notification(f.notifier, NOTICED_MS, f.seat);
                ext_idle_notification_v1_add_listener(n, &NOTICES, NULL);
                while (wl_display_dispatch(display) >= 0) {}
            }
            wl_display_disconnect(display);
        }
        if (!f.notifier) ask_gnome();
        atomic_store(&still_since, -1.0);
        sleep(RETRY_S);
    }
    return NULL;
}

static void start(void) {
    pthread_t thread;
    if (!pthread_create(&thread, NULL, follow_idle, NULL)) pthread_detach(thread);
}

double idle_ms(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, start);
    double since = atomic_load(&still_since);
    return since < 0.0 ? 0.0 : now_ms() - since;
}
