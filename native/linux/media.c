#include "cover.h"
#include "idle.h"
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

#define PLAYER "org.mpris.MediaPlayer2.Player"
#define PLAYER_PATH "/org/mpris/MediaPlayer2"
#define NAMES "org.mpris.MediaPlayer2."
#define CALL_US 700000
#define POLL_MS 1000
#define PATROL_MS 5000
#define HURRY_MS 150
#define HURRIED_POLLS 8
#define RETRY_S 5
#define SEEK_PARTS 10000

enum { TRACK_NONE, TRACK_PAUSED, TRACK_PLAYING };
enum { ORDER_PLAY_PAUSE = 1, ORDER_NEXT, ORDER_PREVIOUS, ORDER_SEEK };

typedef struct {
    int state;
    float progress;
    unsigned int cover, cover_w, cover_h, accent, title_len, artist_len;
    unsigned char title[160], artist[96];
    float seconds;
    unsigned int can_seek;
} MediaTrack;

typedef struct {
    int state;
    bool can_seek;
    int64_t whole, at;
    double rate, said;
    char title[512], artist[512], track[256];
    char *art;
} Song;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static MediaTrack shared;
static int64_t whole, position;
static double rate, said;
static int order, seek_to, bell = -1;

static unsigned int fit(const char *from, unsigned char *out, size_t room) {
    size_t n = strlen(from);
    if (n > room) for (n = room; n > 0 && ((unsigned char)from[n] & 0xc0) == 0x80;) n--;
    for (size_t i = 0; i < n; i++) out[i] = (unsigned char)from[i] < 32 ? ' ' : (unsigned char)from[i];
    return (unsigned int)n;
}

static int64_t read_whole_number(sd_bus_message *m, const char *type) {
    union { int64_t x; uint64_t t; int32_t i; uint32_t u; double d; } v = { 0 };
    if (!strchr("xtiud", type[0]) || type[1] || sd_bus_message_read_basic(m, type[0], &v) < 0) { sd_bus_message_skip(m, type); return 0; }
    switch (type[0]) {
    case 'x': return v.x;
    case 't': return v.t > INT64_MAX ? 0 : (int64_t)v.t;
    case 'i': return v.i;
    case 'u': return v.u;
    default: return isfinite(v.d) && fabs(v.d) < 9e18 ? (int64_t)v.d : 0;
    }
}

static void read_words(sd_bus_message *m, const char *type, char *out, size_t room) {
    const char *one;
    out[0] = 0;
    if (!strcmp(type, "s") || !strcmp(type, "o")) {
        if (sd_bus_message_read_basic(m, type[0], &one) >= 0) snprintf(out, room, "%s", one);
    } else if (!strcmp(type, "as")) {
        if (sd_bus_message_enter_container(m, 'a', "s") < 0) return;
        while (sd_bus_message_read_basic(m, 's', &one) > 0) {
            size_t len = strlen(out);
            if (one[0]) snprintf(out + len, room - len, "%s%s", len ? ", " : "", one);
        }
        sd_bus_message_exit_container(m);
    } else sd_bus_message_skip(m, type);
}

/* Calls `take` for each entry of a dictionary, with the message inside its variant. */
static void each_entry(sd_bus_message *m, void (*take)(sd_bus_message *, const char *, const char *, Song *), Song *song) {
    const char *key, *type;
    if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        if (sd_bus_message_read_basic(m, 's', &key) < 0 || sd_bus_message_peek_type(m, NULL, &type) < 0
            || sd_bus_message_enter_container(m, 'v', type) < 0) return;
        take(m, key, type, song);
        if (sd_bus_message_exit_container(m) < 0 || sd_bus_message_exit_container(m) < 0) return;
    }
    sd_bus_message_exit_container(m);
}

static void take_detail(sd_bus_message *m, const char *key, const char *type, Song *song) {
    const char *art;
    if (!strcmp(key, "mpris:length")) song->whole = read_whole_number(m, type);
    else if (!strcmp(key, "mpris:trackid")) read_words(m, type, song->track, sizeof song->track);
    else if (!strcmp(key, "xesam:title")) read_words(m, type, song->title, sizeof song->title);
    else if (!strcmp(key, "xesam:artist")) read_words(m, type, song->artist, sizeof song->artist);
    else if (!strcmp(key, "mpris:artUrl") && !strcmp(type, "s")) {
        if (sd_bus_message_read_basic(m, 's', &art) >= 0 && art[0]) {
            free(song->art);
            song->art = strdup(art);
        }
    } else sd_bus_message_skip(m, type);
}

static int state_of(const char *words) { return !strcmp(words, "Playing") ? TRACK_PLAYING : !strcmp(words, "Paused") ? TRACK_PAUSED : TRACK_NONE; }

static void take_property(sd_bus_message *m, const char *key, const char *type, Song *song) {
    char words[32];
    int yes;
    if (!strcmp(key, "Metadata") && !strcmp(type, "a{sv}")) each_entry(m, take_detail, song);
    else if (!strcmp(key, "Position")) song->at = read_whole_number(m, type);
    else if (!strcmp(key, "PlaybackStatus")) {
        read_words(m, type, words, sizeof words);
        song->state = state_of(words);
    } else if (!strcmp(key, "CanSeek") && !strcmp(type, "b")) song->can_seek = sd_bus_message_read_basic(m, 'b', &yes) >= 0 && yes;
    else if (!strcmp(key, "Rate") && !strcmp(type, "d")) sd_bus_message_read_basic(m, 'd', &song->rate);
    else sd_bus_message_skip(m, type);
}

static bool read_song(sd_bus *bus, const char *player, Song *song) {
    sd_bus_message *m = NULL;
    *song = (Song){ .rate = 1.0 };
    bool ok = sd_bus_call_method(bus, player, PLAYER_PATH, "org.freedesktop.DBus.Properties", "GetAll", NULL, &m, "s", PLAYER) >= 0;
    if (ok) each_entry(m, take_property, song);
    sd_bus_message_unref(m);
    song->said = now_ms();
    return ok;
}

static int read_state(sd_bus *bus, const char *player) {
    char *words = NULL;
    int state = sd_bus_get_property_string(bus, player, PLAYER_PATH, PLAYER, "PlaybackStatus", NULL, &words) >= 0 ? state_of(words) : TRACK_NONE;
    free(words);
    return state;
}

/* What plays wins, and then what was followed before. */
static bool choose_player(sd_bus *bus, char *player, size_t room) {
    char **names = NULL, best[256] = "";
    int most = -1;
    if (sd_bus_list_names(bus, &names, NULL) < 0) return false;
    for (char **n = names; n && *n; n++) {
        if (!strncmp(*n, NAMES, sizeof NAMES - 1) && strcmp(*n, NAMES "playerctld")) {
            int worth = 2 * read_state(bus, *n) + !strcmp(*n, player);
            if (worth > most) {
                most = worth;
                snprintf(best, sizeof best, "%s", *n);
            }
        }
        free(*n);
    }
    free(names);
    snprintf(player, room, "%s", best);
    return player[0] != 0;
}

static void obey(sd_bus *bus, const char *player, int what, int part) {
    Song song;
    if (what != ORDER_SEEK) {
        sd_bus_call_method(bus, player, PLAYER_PATH, PLAYER, what == ORDER_PLAY_PAUSE ? "PlayPause" : what == ORDER_NEXT ? "Next" : "Previous", NULL, NULL, NULL);
        return;
    }
    if (read_song(bus, player, &song) && song.whole > 0) {
        int64_t to = song.whole / SEEK_PARTS * part;
        bool named = song.track[0] == '/' && !strstr(song.track, "/NoTrack");
        if (!named || sd_bus_call_method(bus, player, PLAYER_PATH, PLAYER, "SetPosition", NULL, NULL, "ox", song.track, to) < 0)
            sd_bus_call_method(bus, player, PLAYER_PATH, PLAYER, "Seek", NULL, NULL, "x", to - song.at);
    }
    free(song.art);
}

static void share(const Song *song) {
    MediaTrack now = { .state = song->state };
    if (now.state != TRACK_NONE) {
        now.title_len = fit(song->title, now.title, sizeof now.title);
        now.artist_len = fit(song->artist, now.artist, sizeof now.artist);
        now.can_seek = song->can_seek && song->whole > 0;
        cover_want(song->art, song->title);
    }
    pthread_mutex_lock(&lock);
    shared = now;
    whole = song->whole;
    position = song->at;
    rate = song->rate;
    said = song->said;
    pthread_mutex_unlock(&lock);
}

static int something_changed(sd_bus_message *m, void *news, sd_bus_error *error) {
    (void)m, (void)error;
    *(bool *)news = true;
    return 0;
}

static int new_name(sd_bus_message *m, void *news, sd_bus_error *error) {
    (void)error;
    const char *name;
    if (sd_bus_message_read_basic(m, 's', &name) >= 0 && !strncmp(name, NAMES, sizeof NAMES - 1)) *(bool *)news = true;
    return 0;
}

static sd_bus *open_bus(bool *news) {
    sd_bus *bus = NULL;
    if (sd_bus_open_user(&bus) < 0) return NULL;
    sd_bus_set_method_call_timeout(bus, CALL_US);
    sd_bus_match_signal(bus, NULL, NULL, PLAYER_PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged", something_changed, news);
    sd_bus_match_signal(bus, NULL, NULL, PLAYER_PATH, PLAYER, "Seeked", something_changed, news);
    sd_bus_match_signal(bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged", new_name, news);
    return bus;
}

static void rest(sd_bus *bus, int ms) {
    struct pollfd on[2] = { { .fd = sd_bus_get_fd(bus), .events = (short)sd_bus_get_events(bus) }, { .fd = bell, .events = POLLIN } };
    uint64_t rings;
    if (poll(on, 2, ms) > 0 && (on[1].revents & POLLIN) && read(bell, &rings, sizeof rings) < 0) return;
}

static void follow_bus(sd_bus *bus, bool *news) {
    char player[256] = "";
    int hurry = 0, state = TRACK_NONE;
    double looked = -1e9;
    for (;;) {
        int done;
        while ((done = sd_bus_process(bus, NULL)) > 0) {}
        if (done < 0) return;
        int every = hurry > 0 ? HURRY_MS : state == TRACK_PLAYING ? POLL_MS : PATROL_MS;
        pthread_mutex_lock(&lock);
        int what = order, part = seek_to;
        order = 0;
        pthread_mutex_unlock(&lock);
        if (what && player[0]) {
            obey(bus, player, what, part);
            hurry = HURRIED_POLLS;
        }
        double left = looked + every - now_ms();
        if (!what && !*news && left > 0.0) {
            rest(bus, (int)left + 1);
            continue;
        }
        *news = false;
        if (hurry > 0) hurry--;
        looked = now_ms();
        Song song = { 0 };
        if (choose_player(bus, player, sizeof player)) read_song(bus, player, &song);
        state = song.state;
        share(&song);
        free(song.art);
    }
}

static void *follow_players(void *unused) {
    (void)unused;
    static bool news;
    for (;;) {
        sd_bus *bus = open_bus(&news);
        if (bus) follow_bus(bus, &news);
        sd_bus_flush_close_unref(bus);
        share(&(Song){ 0 });
        sleep(RETRY_S);
    }
    return NULL;
}

static void ring(void) {
    uint64_t one = 1;
    if (bell >= 0 && write(bell, &one, sizeof one) < 0) return;
}

void widget_music(MediaTrack *out) {
    static bool started;
    if (!started) {
        pthread_t thread;
        if (bell < 0) bell = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        started = bell >= 0 && !pthread_create(&thread, NULL, follow_players, NULL);
        if (started) pthread_detach(thread);
    }
    CoverNote cover = cover_note();
    pthread_mutex_lock(&lock);
    *out = shared;
    double done = (double)position + (out->state == TRACK_PLAYING ? (now_ms() - said) * 1000.0 * rate : 0.0);
    out->progress = whole > 0 ? (float)fmin(fmax(done / (double)whole, 0.0), 1.0) : -1.0f;
    out->seconds = whole > 0 ? (float)((double)whole / 1e6) : 0.0f;
    pthread_mutex_unlock(&lock);
    if (out->state == TRACK_NONE) return;
    out->cover = cover.number;
    out->cover_w = cover.w;
    out->cover_h = cover.h;
    out->accent = cover.accent;
}

void widget_music_do(int what) {
    pthread_mutex_lock(&lock);
    order = what;
    pthread_mutex_unlock(&lock);
    ring();
}

void widget_seek(float part) {
    pthread_mutex_lock(&lock);
    seek_to = (int)(fminf(fmaxf(part, 0.0f), 1.0f) * SEEK_PARTS);
    order = ORDER_SEEK;
    pthread_mutex_unlock(&lock);
    ring();
}
