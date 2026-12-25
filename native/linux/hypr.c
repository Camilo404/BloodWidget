#include "hypr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define ANSWER_US 200000
#define MOST_ANSWER (1024 * 1024)

static int call(const char *what) {
    const char *runtime = getenv("XDG_RUNTIME_DIR"), *instance = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    struct sockaddr_un to = { .sun_family = AF_UNIX };
    if (!runtime || !instance) return -1;
    int len = snprintf(to.sun_path, sizeof to.sun_path, "%s/hypr/%s/.socket.sock", runtime, instance);
    if (len < 0 || (size_t)len >= sizeof to.sun_path) return -1;
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    struct timeval patience = { .tv_usec = ANSWER_US };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
    size_t size = strlen(what);
    if (connect(s, (struct sockaddr *)&to, sizeof to) || send(s, what, size, MSG_NOSIGNAL) != (ssize_t)size) {
        close(s);
        return -1;
    }
    return s;
}

static char *ask(const char *what) {
    int s = call(what);
    size_t room = 16384, size = 0;
    char *text = s < 0 ? NULL : malloc(room);
    while (text) {
        ssize_t got = read(s, text + size, room - size - 1);
        if (got < 0) { free(text); text = NULL; }
        if (got <= 0) break;
        size += (size_t)got;
        if (room - size > 1) continue;
        char *more = room < MOST_ANSWER ? realloc(text, room *= 2) : NULL;
        if (!more) free(text);
        text = more;
    }
    if (s >= 0) close(s);
    if (text) text[size] = 0;
    return text;
}

static const char *after_text(const char *at) {
    for (at++; *at && *at != '"'; at++) if (*at == '\\' && at[1]) at++;
    return *at ? at + 1 : at;
}

static const char *after_value(const char *at) {
    int depth = 0;
    while (*at) {
        if (*at == '"') {
            at = after_text(at);
            if (!depth) return at;
            continue;
        }
        if (!depth && (*at == ',' || *at == '}' || *at == ']')) return at;
        if (*at == '{' || *at == '[') depth++;
        if ((*at == '}' || *at == ']') && !--depth) return at + 1;
        at++;
    }
    return at;
}

static const char *skip_space(const char *at) { return at + strspn(at, " \t\r\n:,"); }

static const char *value_of(const char *object, const char *key) {
    size_t len = strlen(key);
    if (!object || *object != '{') return NULL;
    for (const char *at = skip_space(object + 1); *at == '"';) {
        const char *end = after_text(at), *value = skip_space(end);
        if ((size_t)(end - at) == len + 2 && !strncmp(at + 1, key, len)) return value;
        at = skip_space(after_value(value));
    }
    return NULL;
}

static double number_of(const char *object, const char *key) {
    const char *value = value_of(object, key);
    return value ? strtod(value, NULL) : 0.0;
}

static bool truth_of(const char *object, const char *key) {
    const char *value = value_of(object, key);
    return value && !strncmp(value, "true", 4);
}

static const char *first_in(const char *list) {
    if (!list || *(list = skip_space(list)) != '[') return NULL;
    list = skip_space(list + 1);
    return *list == '{' ? list : NULL;
}

static const char *next_in(const char *object) {
    object = skip_space(after_value(object));
    return *object == '{' ? object : NULL;
}

int monitors_in(const char *text, Monitor *out) {
    int n = 0;
    for (const char *m = first_in(text); m && n < MOST_MONITORS; m = next_in(m)) {
        double scale = number_of(m, "scale"), w = number_of(m, "width"), h = number_of(m, "height");
        if (truth_of(m, "disabled") || scale <= 0.0 || w <= 0.0 || h <= 0.0) continue;
        if ((int)number_of(m, "transform") & 1) { double was = w; w = h; h = was; }
        int x = (int)number_of(m, "x"), y = (int)number_of(m, "y"), bars[4] = { 0 };
        const char *reserved = value_of(m, "reserved");
        if (reserved) sscanf(reserved, "[%d ,%d ,%d ,%d", &bars[0], &bars[1], &bars[2], &bars[3]);
        Box whole = { x, y, x + (int)lround(w / scale), y + (int)lround(h / scale) };
        Box free = { whole.left + bars[0], whole.top + bars[1], whole.right - bars[2], whole.bottom - bars[3] };
        out[n++] = (Monitor){ whole, free, (float)scale, (int)number_of(value_of(m, "activeWorkspace"), "id") };
    }
    return n;
}

bool full_screen_in(const char *workspaces, const char *clients, int workspace) {
    bool some = false;
    for (const char *w = first_in(workspaces); w && !some; w = next_in(w))
        some = (int)number_of(w, "id") == workspace && truth_of(w, "hasfullscreen");
    if (!some) return false;
    for (const char *c = first_in(clients); c; c = next_in(c))
        if ((int)number_of(value_of(c, "workspace"), "id") == workspace && (int)number_of(c, "fullscreen") & 2) return true;
    return false;
}

int hypr_monitors(Monitor *out) {
    char *text = ask("j/monitors");
    int n = text ? monitors_in(text, out) : 0;
    free(text);
    return n;
}

bool hypr_cursor(double *x, double *y) {
    char *text = ask("cursorpos");
    bool ok = text && sscanf(text, "%lf ,%lf", x, y) == 2;
    free(text);
    return ok;
}

bool hypr_full_screen(int workspace) {
    char *workspaces = ask("j/workspaces"), *clients = NULL;
    bool some = workspaces && strstr(workspaces, "\"hasfullscreen\": true");
    if (some) clients = ask("j/clients");
    some = some && clients && full_screen_in(workspaces, clients, workspace);
    free(workspaces);
    free(clients);
    return some;
}

bool hypr_animates(void) {
    char *text = ask("j/getoption animations:enabled");
    bool off = text && (strstr(text, "\"bool\": false") || strstr(text, "\"int\": 0"));
    free(text);
    return !off;
}
