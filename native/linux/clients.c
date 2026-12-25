#include "clients.h"
#include "../shared/widget.h"
#include "idle.h"
#include "meters.h"
#include "worker.h"
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LEAST_MS 900.0
#define FORGET_MS 5000.0
#define TEXT_ROOM 8192
#define CARD_ROOM 32

static Engine *engine_named(Client *c, const char *name, size_t len) {
    for (int i = 0; i < c->engine_count; i++)
        if (strlen(c->engines[i].name) == len && !strncmp(c->engines[i].name, name, len)) return &c->engines[i];
    if (c->engine_count == MOST_ENGINES || !len || len >= sizeof c->engines->name) return NULL;
    Engine *e = &c->engines[c->engine_count++];
    memcpy(e->name, name, len);
    e->count = 1;
    return e;
}

static unsigned long long bytes_in(const char *value) {
    unsigned long long n = 0;
    char unit[8] = "";
    if (sscanf(value, "%llu %7s", &n, unit) < 1) return 0;
    return !strcmp(unit, "KiB") ? n << 10 : !strcmp(unit, "MiB") ? n << 20 : !strcmp(unit, "GiB") ? n << 30 : n;
}

static const char *after(const char *key, const char *start) {
    size_t len = strlen(start);
    return strncmp(key, start, len) ? NULL : key + len;
}

/* The format is in Documentation/gpu/drm-usage-stats.rst of the kernel: i915 tells nanoseconds and xe tells cycles. */
bool client_in(const char *text, const char *card, Client *out) {
    bool ours = false, known = false;
    unsigned long long lent = 0;
    memset(out, 0, sizeof *out);
    for (const char *line = text; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        const char *colon = line + strcspn(line, ":\n"), *name;
        if (*colon != ':' || !after(line, "drm-")) continue;
        const char *value = colon + 1 + strspn(colon + 1, " \t");
        Engine *e;
        if (after(line, "drm-pdev:")) ours = !strncmp(value, card, strlen(card));
        else if (after(line, "drm-client-id:")) known = sscanf(value, "%llu", &out->id) == 1;
        else if (after(line, "drm-resident-")) out->bytes += bytes_in(value);
        else if (after(line, "drm-shared-")) lent += bytes_in(value);
        else if ((name = after(line, "drm-engine-capacity-"))) {
            if ((e = engine_named(out, name, (size_t)(colon - name))) && (sscanf(value, "%u", &e->count) != 1 || !e->count)) e->count = 1;
        } else if ((name = after(line, "drm-engine-")) || (name = after(line, "drm-cycles-"))) {
            if ((e = engine_named(out, name, (size_t)(colon - name)))) sscanf(value, "%llu", &e->busy);
        } else if ((name = after(line, "drm-total-cycles-"))) {
            if ((e = engine_named(out, name, (size_t)(colon - name)))) sscanf(value, "%llu", &e->all);
        }
    }
    /* What a program shares, nearly always with the compositor, is told by both: each one counts half. */
    out->bytes -= (lent < out->bytes ? lent : out->bytes) / 2;
    return ours && known;
}

static Client *client_with(const Clients *all, unsigned long long id) {
    for (size_t i = 0; i < all->count; i++) if (all->items[i].id == id) return &all->items[i];
    return NULL;
}

static bool add_client(Clients *all, const Client *one) {
    if (client_with(all, one->id)) return true;
    if (all->count == all->room) {
        size_t room = all->room ? 2 * all->room : 32;
        Client *more = realloc(all->items, room * sizeof *more);
        if (!more) return false;
        all->items = more;
        all->room = room;
    }
    all->items[all->count++] = *one;
    return true;
}

static void clients_in_process(int proc, const char *id, const char *card, Clients *out) {
    char path[300], text[TEXT_ROOM];
    snprintf(path, sizeof path, "%s/fd", id);
    int folder = openat(proc, path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *files = folder < 0 ? NULL : fdopendir(folder);
    if (!files) {
        if (folder >= 0) close(folder);
        return;
    }
    for (struct dirent *one; (one = readdir(files));) {
        ssize_t len = readlinkat(folder, one->d_name, text, sizeof text - 1);
        if (len < 9 || strncmp(text, "/dev/dri/", 9)) continue;
        snprintf(path, sizeof path, "%s/fdinfo/%s", id, one->d_name);
        int file = openat(proc, path, O_RDONLY | O_CLOEXEC);
        if (file < 0) continue;
        size_t got = 0;
        while (got < sizeof text - 1 && (len = read(file, text + got, sizeof text - 1 - got)) > 0) got += (size_t)len;
        close(file);
        text[got] = 0;
        Client c;
        if (client_in(text, card, &c)) add_client(out, &c);
    }
    closedir(files);
}

bool clients_of(const char *proc, const char *card, Clients *out) {
    out->count = 0;
    DIR *all = opendir(proc);
    if (!all) return false;
    for (struct dirent *one; (one = readdir(all));)
        if (isdigit((unsigned char)one->d_name[0])) clients_in_process(dirfd(all), one->d_name, card, out);
    closedir(all);
    out->at = now_ms();
    return true;
}

/* The busiest engine tells the use of the card. A client may report less than before for a moment: its larger value stays. */
float use_between(Clients *last, const Clients *now) {
    double passed = (now->at - last->at) * 1e6, most = 0.0;
    struct { const char *name; double use; } sums[4 * MOST_ENGINES];
    int count = 0;
    for (size_t i = 0; i < now->count; i++) {
        Client *c = &now->items[i], *before = client_with(last, c->id);
        for (int k = 0; before && k < c->engine_count; k++) {
            Engine *e = &c->engines[k], *was = NULL;
            for (int j = 0; j < before->engine_count; j++) if (!strcmp(before->engines[j].name, e->name)) was = &before->engines[j];
            if (!was) continue;
            if (e->busy < was->busy) e->busy = was->busy;
            double whole = e->all ? (e->all > was->all ? (double)(e->all - was->all) : 0.0) : passed;
            if (whole <= 0.0) continue;
            int s = 0;
            while (s < count && strcmp(sums[s].name, e->name)) s++;
            if (s == (int)(sizeof sums / sizeof *sums)) continue;
            if (s == count) {
                sums[count].name = e->name;
                sums[count++].use = 0.0;
            }
            sums[s].use += 100.0 * (double)(e->busy - was->busy) / whole / e->count;
        }
    }
    for (int s = 0; s < count; s++) if (sums[s].use > most) most = sums[s].use;
    return (float)(most > 100.0 ? 100.0 : most);
}

static pthread_mutex_t clients_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t clients_wake = PTHREAD_COND_INITIALIZER;
static char wanted_card[CARD_ROOM];
static bool clients_asked;
static float clients_use = NO_READING, clients_gb;
static double clients_at = -1e9;

static void *follow_clients(void *unused) {
    (void)unused;
    Clients last = { 0 }, now = { 0 };
    char card[CARD_ROOM] = "";
    for (;;) {
        pthread_mutex_lock(&clients_lock);
        while (!clients_asked) pthread_cond_wait(&clients_wake, &clients_lock);
        clients_asked = false;
        bool same = !strcmp(card, wanted_card);
        memcpy(card, wanted_card, sizeof card);
        pthread_mutex_unlock(&clients_lock);
        double since = now_ms() - last.at;
        bool useful = same && last.items && since < FORGET_MS;
        if (useful && since < LEAST_MS) continue;
        if (!clients_of("/proc", card, &now)) continue;
        double bytes = 0.0;
        bool told = false;
        for (size_t i = 0; i < now.count; i++) {
            bytes += (double)now.items[i].bytes;
            told = told || now.items[i].engine_count;
        }
        float use = useful && told ? use_between(&last, &now) : NO_READING;
        pthread_mutex_lock(&clients_lock);
        clients_use = use;
        clients_gb = (float)(bytes / GB);
        clients_at = now_ms();
        pthread_mutex_unlock(&clients_lock);
        Clients spare = last;
        last = now;
        now = spare;
    }
    return NULL;
}

bool clients_read(const char *card, float *use, float *used_gb) {
    static bool started;
    pthread_mutex_lock(&clients_lock);
    if (!started) started = start_worker(follow_clients);
    if (strcmp(wanted_card, card)) {
        snprintf(wanted_card, sizeof wanted_card, "%s", card);
        clients_at = -1e9;
    }
    bool ok = now_ms() - clients_at < FORGET_MS && clients_use >= 0.0f;
    *use = clients_use;
    *used_gb = clients_gb;
    clients_asked = true;
    pthread_cond_signal(&clients_wake);
    pthread_mutex_unlock(&clients_lock);
    return ok;
}
