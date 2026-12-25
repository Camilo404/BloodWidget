#include "../shared/widget.h"
#include "hypr.h"
#include "idle.h"
#include "panel.h"
#include "screens.h"
#include <fcntl.h>
#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define WIDGET "BloodWidget"
#define AMBIENT "BloodWidget ambient"
#define MIDDLE_X 150
#define MIDDLE_Y 40
#define MONITORS_MS 250.0
#define COVERED_MS 500.0
#define CALM_MS 5000.0

enum { LAYER_BOTTOM = 1, LAYER_TOP = 2, LAYER_OVERLAY = 3 };
enum { KEYS_NONE, KEYS_ALL };

static int lock_file = -1;
static struct timespec last_call;
static Monitor monitors[MOST_MONITORS];
static int monitor_count;
static bool resting, reshape;
static float zoom = 1.0f;

static bool due(double *last, double every) {
    double now = now_ms();
    if (*last > 0.0 && now - *last < every) return false;
    *last = now;
    return true;
}

static bool on_hyprland(void) { return getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL; }

static void see_monitors(bool x11) {
    static double seen;
    if (!due(&seen, MONITORS_MS)) return;
    Monitor now[MOST_MONITORS];
    int n = x11 ? x11_monitors(now) : on_hyprland() ? hypr_monitors(now) : wayland_monitors(now);
    if (!n) return;
    memcpy(monitors, now, sizeof now);
    monitor_count = n;
}

static bool holds(const Box *b, int x, int y) { return x >= b->left && x < b->right && y >= b->top && y < b->bottom; }

static long distance(const Box *b, int x, int y) {
    long dx = x < b->left ? b->left - x : x >= b->right ? x - b->right + 1 : 0;
    long dy = y < b->top ? b->top - y : y >= b->bottom ? y - b->bottom + 1 : 0;
    return dx * dx + dy * dy;
}

static const Monitor *monitor_at(int x, int y) {
    const Monitor *best = NULL;
    for (int i = 0; i < monitor_count; i++)
        if (!best || distance(&monitors[i].whole, x, y) < distance(&best->whole, x, y)) best = &monitors[i];
    return best;
}

static const Monitor *own_monitor(BloodLinuxPanel *own) {
    if (!blood_linux_panel_read(WIDGET, own)) return NULL;
    see_monitors(own->x11);
    return monitor_at(own->x + MIDDLE_X, own->y + MIDDLE_Y);
}

int widget_called(void);

int widget_first_instance(void) {
    char path[512];
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    snprintf(path, sizeof path, "%s/blood-widget.lock", runtime ? runtime : "/tmp");
    lock_file = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (on_hyprland()) blood_linux_panel_cursor_source(hypr_cursor);
    if (lock_file < 0) return 1;
    if (flock(lock_file, LOCK_EX | LOCK_NB)) {
        futimens(lock_file, NULL);
        return 0;
    }
    widget_called();
    return 1;
}

int widget_called(void) {
    struct stat now;
    if (lock_file < 0 || fstat(lock_file, &now)) return 0;
    bool called = last_call.tv_sec && (now.st_mtim.tv_sec != last_call.tv_sec || now.st_mtim.tv_nsec != last_call.tv_nsec);
    last_call = now.st_mtim;
    return called;
}

int widget_covered(void) {
    static double seen;
    static int covered;
    BloodLinuxPanel own;
    const Monitor *m = own_monitor(&own);
    if (m && due(&seen, COVERED_MS)) covered = own.x11 ? x11_full_screen() && !resting : on_hyprland() && hypr_full_screen(m->workspace);
    return covered;
}

void widget_set_level(int level) {
    BloodLinuxPanel own;
    const Monitor *m = own_monitor(&own);
    if (!m) return;
    if (!own.down) blood_linux_panel_output(WIDGET, m->whole.left, m->whole.top);
    blood_linux_panel_layer(WIDGET, level == LEVEL_DESKTOP ? LAYER_BOTTOM : LAYER_TOP, KEYS_NONE);
}

void widget_zoom(float k) {
    reshape = k != zoom;
    zoom = k;
}

double widget_now_ms(void) { return now_ms(); }

void widget_pointer(WidgetPointer *out) {
    BloodLinuxPanel own;
    memset(out, 0, sizeof *out);
    if (!blood_linux_panel_read(WIDGET, &own)) return;
    *out = (WidgetPointer){
        (float)own.hand_x, (float)own.hand_y, own.inside, own.down,
        (float)(own.x + own.hand_x * zoom), (float)(own.y + own.hand_y * zoom),
    };
}

static bool nothing_at(int x, int y) {
    for (int i = 0; i < monitor_count; i++) if (holds(&monitors[i].whole, x, y)) return false;
    return true;
}

void widget_screen(WidgetScreen *out, int with_taskbar) {
    (void)with_taskbar;
    memset(out, 0, sizeof *out);
    BloodLinuxPanel own;
    const Monitor *m = own_monitor(&own);
    if (!m) return;
    Box all = m->whole;
    int x = (all.left + all.right) / 2, y = (all.top + all.bottom) / 2;
    out->left = (float)m->free.left / zoom;
    out->top = (float)m->free.top / zoom;
    out->right = (float)m->free.right / zoom;
    out->bottom = (float)m->free.bottom / zoom;
    out->free_left = nothing_at(all.left - 1, y);
    out->free_top = nothing_at(x, all.top - 1);
    out->free_right = nothing_at(all.right, y);
    out->free_bottom = nothing_at(x, all.bottom);
}

int widget_shape(float x, float y, float w, float h) {
    static float last[4] = { -1.0f };
    float now[4] = { x, y, w, h };
    if (!reshape && !memcmp(now, last, sizeof now)) return 1;
    int32_t part[4] = { (int32_t)floorf(x), (int32_t)floorf(y), (int32_t)ceilf(w), (int32_t)ceilf(h) };
    if (!blood_linux_panel_touch(WIDGET, w > 0.0f ? part : NULL)) return 0;
    memcpy(last, now, sizeof now);
    reshape = false;
    return 1;
}

void widget_rest(WidgetRest *out) {
    memset(out, 0, sizeof *out);
    BloodLinuxPanel own, ambient;
    double x, y;
    const Monitor *m = own_monitor(&own);
    if (!m) return;
    Box all = m->whole;
    *out = (WidgetRest){
        .idle_ms = (float)idle_ms(), .scale = ceilf(m->scale), .x = (float)all.left, .y = (float)all.top,
        .w = (float)(all.right - all.left), .h = (float)(all.bottom - all.top), .busy = widget_covered(),
    };
    if (own.x11 || !on_hyprland()) {
        if (!blood_linux_panel_read(AMBIENT, &ambient)) return;
        x = ambient.x + ambient.hand_x;
        y = ambient.y + ambient.hand_y;
    } else if (!hypr_cursor(&x, &y)) return;
    out->hand_x = (float)(x - all.left);
    out->hand_y = (float)(y - all.top);
}

int widget_can_pick(void) { return 0; }

void widget_pick(int what, int english) { (void)what, (void)english; }

void widget_picked(WidgetPick *out) { memset(out, 0, sizeof *out); }

int widget_copy_color(unsigned int color) {
    (void)color;
    return 0;
}

void widget_attend(int on, int hide) {
    static int hidden;
    BloodLinuxPanel own;
    const Monitor *m = on ? own_monitor(&own) : NULL;
    resting = on;
    if (m) {
        blood_linux_panel_output(AMBIENT, m->whole.left, m->whole.top);
        blood_linux_panel_layer(AMBIENT, LAYER_OVERLAY, KEYS_ALL);
    }
    if (hide || hidden) blood_linux_panel_hide_cursor(AMBIENT, hide);
    hidden = hide;
}

static bool desktop_animates(void) {
    static GSettings *look;
    if (!look) {
        GSettingsSchemaSource *all = g_settings_schema_source_get_default();
        GSettingsSchema *schema = all ? g_settings_schema_source_lookup(all, "org.gnome.desktop.interface", TRUE) : NULL;
        bool known = schema && g_settings_schema_has_key(schema, "enable-animations");
        if (schema) g_settings_schema_unref(schema);
        if (!known) return true;
        look = g_settings_new("org.gnome.desktop.interface");
    }
    return g_settings_get_boolean(look, "enable-animations");
}

int widget_calm(void) {
    static double seen;
    static int calm;
    if (due(&seen, CALM_MS)) calm = on_hyprland() ? !hypr_animates() : !desktop_animates();
    return calm;
}
