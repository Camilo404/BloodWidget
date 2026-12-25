#include "screens.h"
#include "protocols/xdg-output-unstable-v1-client-protocol.h"
#include "protocols/xdg-output-unstable-v1-protocol.c"
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include <xcb/randr.h>
#include <xcb/xcb.h>

typedef struct { uint32_t name; struct wl_output *output; struct zxdg_output_v1 *shape; int x, y, w, h, wide; } Screen;

static struct wl_display *display;
static struct zxdg_output_manager_v1 *shapes;
static Screen screens[MOST_MONITORS];

static void placed(void *data, struct zxdg_output_v1 *o, int32_t x, int32_t y) {
    (void)o;
    Screen *s = data;
    s->x = x;
    s->y = y;
}

static void sized(void *data, struct zxdg_output_v1 *o, int32_t w, int32_t h) {
    (void)o;
    Screen *s = data;
    s->w = w;
    s->h = h;
}

static void told(void *data, struct zxdg_output_v1 *o) { (void)data, (void)o; }
static void named(void *data, struct zxdg_output_v1 *o, const char *text) { (void)data, (void)o, (void)text; }

static const struct zxdg_output_v1_listener SHAPE = { .logical_position = placed, .logical_size = sized, .done = told, .name = named, .description = named };

static void geometry(void *data, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t sub, const char *make, const char *model, int32_t turn) {
    (void)data, (void)o, (void)x, (void)y, (void)w, (void)h, (void)sub, (void)make, (void)model, (void)turn;
}

static void mode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t rate) {
    (void)o, (void)rate;
    Screen *s = data;
    if (flags & WL_OUTPUT_MODE_CURRENT) s->wide = w > h ? w : h;
}

static const struct wl_output_listener OUTPUT = { .geometry = geometry, .mode = mode };

static void measure_screens(void) {
    for (int i = 0; i < MOST_MONITORS && shapes; i++) {
        if (!screens[i].output || screens[i].shape) continue;
        screens[i].shape = zxdg_output_manager_v1_get_xdg_output(shapes, screens[i].output);
        zxdg_output_v1_add_listener(screens[i].shape, &SHAPE, &screens[i]);
    }
}

static void found(void *data, struct wl_registry *r, uint32_t name, const char *what, uint32_t version) {
    (void)data, (void)version;
    if (!strcmp(what, zxdg_output_manager_v1_interface.name)) shapes = wl_registry_bind(r, name, &zxdg_output_manager_v1_interface, 1);
    for (int i = 0; i < MOST_MONITORS && !strcmp(what, wl_output_interface.name); i++) {
        if (screens[i].output) continue;
        screens[i] = (Screen){ .name = name, .output = wl_registry_bind(r, name, &wl_output_interface, 1) };
        wl_output_add_listener(screens[i].output, &OUTPUT, &screens[i]);
        break;
    }
    measure_screens();
}

static void lost(void *data, struct wl_registry *r, uint32_t name) {
    (void)data, (void)r;
    for (int i = 0; i < MOST_MONITORS; i++) {
        if (!screens[i].output || screens[i].name != name) continue;
        if (screens[i].shape) zxdg_output_v1_destroy(screens[i].shape);
        wl_output_destroy(screens[i].output);
        screens[i] = (Screen){ 0 };
    }
}

static const struct wl_registry_listener GLOBALS = { .global = found, .global_remove = lost };

/* These desktops do not tell which part their bars take. */
int wayland_monitors(Monitor *out) {
    static bool tried;
    if (!tried) {
        tried = true;
        display = wl_display_connect(NULL);
        if (!display) return 0;
        wl_registry_add_listener(wl_display_get_registry(display), &GLOBALS, NULL);
        wl_display_roundtrip(display);
        wl_display_roundtrip(display);
    }
    if (!display || wl_display_roundtrip(display) < 0) return 0;
    int n = 0;
    for (int i = 0; i < MOST_MONITORS; i++) {
        const Screen *s = &screens[i];
        if (!s->output || s->w <= 0 || s->h <= 0) continue;
        Box all = { s->x, s->y, s->x + s->w, s->y + s->h };
        float scale = (float)s->wide / (float)(s->w > s->h ? s->w : s->h);
        out[n++] = (Monitor){ all, all, scale < 1.0f ? 1.0f : scale, 0 };
    }
    return n;
}

static xcb_connection_t *server;
static xcb_window_t root;

static bool reach_server(void) {
    static bool tried;
    if (!tried) {
        tried = true;
        int number = 0;
        server = xcb_connect(NULL, &number);
        if (!xcb_connection_has_error(server)) {
            xcb_screen_iterator_t all = xcb_setup_roots_iterator(xcb_get_setup(server));
            for (; number > 0 && all.rem > 1; number--) xcb_screen_next(&all);
            if (all.rem) root = all.data->root;
        }
    }
    return root && !xcb_connection_has_error(server);
}

static int read_property(xcb_window_t of, const char *name, uint32_t *out, int room) {
    xcb_intern_atom_reply_t *atom = xcb_intern_atom_reply(server, xcb_intern_atom(server, 1, (uint16_t)strlen(name), name), NULL);
    if (!atom) return 0;
    xcb_get_property_reply_t *p = xcb_get_property_reply(server, xcb_get_property(server, 0, of, atom->atom, XCB_ATOM_ANY, 0, (uint32_t)room), NULL);
    int n = p && p->format == 32 ? xcb_get_property_value_length(p) / 4 : 0;
    if (n > room) n = room;
    if (n) memcpy(out, xcb_get_property_value(p), (size_t)n * 4);
    free(p);
    free(atom);
    return n;
}

static int larger(int a, int b) { return a > b ? a : b; }
static int smaller(int a, int b) { return a < b ? a : b; }

/* The work area is one box around every monitor, so it only says what the bars at the outer edges take. */
int x11_monitors(Monitor *out) {
    uint32_t area[4];
    int n = 0;
    if (!reach_server()) return 0;
    bool known = read_property(root, "_NET_WORKAREA", area, 4) == 4;
    xcb_randr_get_monitors_reply_t *all = xcb_randr_get_monitors_reply(server, xcb_randr_get_monitors(server, root, 1), NULL);
    if (!all) return 0;
    for (xcb_randr_monitor_info_iterator_t m = xcb_randr_get_monitors_monitors_iterator(all); m.rem && n < MOST_MONITORS; xcb_randr_monitor_info_next(&m)) {
        Box whole = { m.data->x, m.data->y, m.data->x + m.data->width, m.data->y + m.data->height }, free = whole;
        if (known) {
            Box work = { (int)area[0], (int)area[1], (int)(area[0] + area[2]), (int)(area[1] + area[3]) };
            Box part = { larger(whole.left, work.left), larger(whole.top, work.top), smaller(whole.right, work.right), smaller(whole.bottom, work.bottom) };
            if (part.right > part.left && part.bottom > part.top) free = part;
        }
        out[n++] = (Monitor){ whole, free, 1.0f, 0 };
    }
    free(all);
    return n;
}

bool x11_full_screen(void) {
    uint32_t window, states[32], full = 0;
    if (!reach_server() || read_property(root, "_NET_ACTIVE_WINDOW", &window, 1) != 1 || !window) return false;
    xcb_intern_atom_reply_t *atom = xcb_intern_atom_reply(server, xcb_intern_atom(server, 1, 24, "_NET_WM_STATE_FULLSCREEN"), NULL);
    if (atom) full = atom->atom;
    free(atom);
    int n = read_property(window, "_NET_WM_STATE", states, 32);
    for (int i = 0; i < n; i++) if (full && states[i] == full) return true;
    return false;
}
