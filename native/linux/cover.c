#include "cover.h"
#include "../shared/accent.h"
#include "idle.h"
#include <curl/curl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DARK_LEVEL 24
#define LARGEST_SIDE 4096
#define MOST_BYTES (16u * 1024 * 1024)
#define CONNECT_S 4L
#define WHOLE_S 10L
#define TRIES 8
#define AGAIN_MS 700

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static Cover shown;
static LargeCover shown_large;
static CoverNote note;
static char *wanted;
static char wanted_title[256];
static unsigned int turn;

static bool dark_row(const GdkPixbuf *p, int y) {
    int channels = gdk_pixbuf_get_n_channels(p), w = gdk_pixbuf_get_width(p);
    const guint8 *row = gdk_pixbuf_read_pixels(p) + (size_t)y * (size_t)gdk_pixbuf_get_rowstride(p);
    for (int x = 0; x < w; x++) for (int c = 0; c < 3; c++) if (row[x * channels + c] > DARK_LEVEL) return false;
    return true;
}

static GdkPixbuf *useful_part(GdkPixbuf *p) {
    int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), band = 0;
    if (w * 3 == h * 4) {
        band = h / 8;
        for (int i = 1; i < 8 && band; i++) if (!dark_row(p, band * i / 8) || !dark_row(p, h - 1 - band * i / 8)) band = 0;
        if (band && dark_row(p, h / 2)) band = 0;
    }
    int tall = h - 2 * band, wide = w;
    if (wide * COVER_H > tall * COVER_W) wide = tall * COVER_W / COVER_H;
    if (tall > wide) tall = wide;
    return gdk_pixbuf_new_subpixbuf(p, (w - wide) / 2, (h - tall) / 2, wide, tall);
}

static bool scale_to(const GdkPixbuf *part, unsigned int widest, unsigned int h, unsigned int *w, unsigned char *pixels) {
    unsigned int wide = (unsigned int)(gdk_pixbuf_get_width(part) * (int)h / gdk_pixbuf_get_height(part)) & ~1u;
    if (wide > widest) wide = widest;
    GdkPixbuf *small = gdk_pixbuf_scale_simple(part, (int)wide, (int)h, GDK_INTERP_BILINEAR);
    if (!small) return false;
    int channels = gdk_pixbuf_get_n_channels(small);
    for (unsigned int y = 0; y < h; y++) {
        const guint8 *row = gdk_pixbuf_read_pixels(small) + (size_t)y * (size_t)gdk_pixbuf_get_rowstride(small);
        for (unsigned int x = 0; x < wide; x++) {
            unsigned char *to = pixels + ((size_t)y * wide + x) * 4;
            memcpy(to, row + x * (unsigned int)channels, 3);
            to[3] = channels == 4 ? row[x * 4 + 3] : 255;
        }
    }
    g_object_unref(small);
    *w = wide;
    return true;
}

static void check_size(GdkPixbufLoader *loader, int w, int h, void *fits) {
    (void)loader;
    *(bool *)fits = w >= 16 && h >= 16 && w <= LARGEST_SIDE && h <= LARGEST_SIDE;
}

bool cover_decode(const unsigned char *bytes, size_t size, Cover *out, LargeCover *large) {
    bool fits = false, ok = false;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(check_size), &fits);
    bool whole = gdk_pixbuf_loader_write(loader, bytes, size, NULL);
    whole = gdk_pixbuf_loader_close(loader, NULL) && whole;
    GdkPixbuf *p = whole && fits ? gdk_pixbuf_loader_get_pixbuf(loader) : NULL;
    GdkPixbuf *part = p && gdk_pixbuf_get_bits_per_sample(p) == 8 ? useful_part(p) : NULL;
    if (part) {
        out->h = COVER_H;
        large->h = LARGE_H;
        ok = scale_to(part, COVER_W, COVER_H, &out->w, out->pixels) && scale_to(part, LARGE_W, LARGE_H, &large->w, large->pixels);
        g_object_unref(part);
    }
    g_object_unref(loader);
    return ok;
}

typedef struct { unsigned char *bytes; size_t size; } Answer;

static size_t take(char *data, size_t one, size_t count, void *to) {
    Answer *a = to;
    size_t more = one * count;
    unsigned char *bytes = a->size + more <= MOST_BYTES ? realloc(a->bytes, a->size + more) : NULL;
    if (!bytes) return 0;
    memcpy(bytes + a->size, data, more);
    *a = (Answer){ bytes, a->size + more };
    return more;
}

static Answer download(const char *address) {
    Answer a = { 0 };
    CURL *web = curl_easy_init();
    if (!web) return a;
    curl_easy_setopt(web, CURLOPT_URL, address);
    curl_easy_setopt(web, CURLOPT_PROTOCOLS_STR, "https,http");
    curl_easy_setopt(web, CURLOPT_REDIR_PROTOCOLS_STR, "https,http");
    curl_easy_setopt(web, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(web, CURLOPT_MAXREDIRS, 4L);
    curl_easy_setopt(web, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(web, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(web, CURLOPT_CONNECTTIMEOUT, CONNECT_S);
    curl_easy_setopt(web, CURLOPT_TIMEOUT, WHOLE_S);
    curl_easy_setopt(web, CURLOPT_USERAGENT, "BloodWidget");
    curl_easy_setopt(web, CURLOPT_WRITEFUNCTION, take);
    curl_easy_setopt(web, CURLOPT_WRITEDATA, &a);
    if (curl_easy_perform(web) != CURLE_OK) {
        free(a.bytes);
        a = (Answer){ 0 };
    }
    curl_easy_cleanup(web);
    return a;
}

static Answer read_file(const char *address) {
    Answer a = { 0 };
    char *path = address[0] == '/' ? g_strdup(address) : g_filename_from_uri(address, NULL, NULL);
    FILE *f = path && g_file_test(path, G_FILE_TEST_IS_REGULAR) ? fopen(path, "re") : NULL;
    unsigned char piece[16384];
    for (size_t got; f && (got = fread(piece, 1, sizeof piece, f));) if (!take((char *)piece, 1, got, &a)) break;
    if (f) fclose(f);
    g_free(path);
    return a;
}

static Answer unpack(const char *address) {
    Answer a = { 0 };
    const char *data = strstr(address, ";base64,");
    if (!data) return a;
    gsize size = 0;
    guchar *bytes = g_base64_decode(data + 8, &size);
    if (size && size <= MOST_BYTES) take((char *)bytes, 1, size, &a);
    g_free(bytes);
    return a;
}

static Answer fetch(const char *address) {
    if (!strncmp(address, "https://", 8) || !strncmp(address, "http://", 7)) return download(address);
    if (!strncmp(address, "file://", 7) || address[0] == '/') return read_file(address);
    if (!strncmp(address, "data:image/", 11)) return unpack(address);
    return (Answer){ 0 };
}

static void show(const Cover *fresh, const LargeCover *large) {
    if (fresh->w == shown.w && !memcmp(fresh->pixels, shown.pixels, (size_t)fresh->w * COVER_H * 4)) return;
    unsigned int accent = accent_of_picture(fresh);
    shown = *fresh;
    shown_large = *large;
    note = (CoverNote){ note.number + 1, fresh->w, fresh->h, accent };
}

static void *follow_covers(void *unused) {
    (void)unused;
    static Cover fresh;
    static LargeCover large;
    unsigned int done = 0;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    pthread_mutex_lock(&lock);
    for (;;) {
        while (turn == done) pthread_cond_wait(&wake, &lock);
        unsigned int now = turn;
        char *address = wanted ? strdup(wanted) : NULL;
        bool ok = false;
        for (int i = 0; address && !ok && i < TRIES && turn == now; i++) {
            pthread_mutex_unlock(&lock);
            if (i) g_usleep(AGAIN_MS * 1000);
            Answer a = fetch(address);
            memset(&fresh, 0, sizeof fresh);
            large.w = 0;
            ok = a.size && cover_decode(a.bytes, a.size, &fresh, &large);
            free(a.bytes);
            pthread_mutex_lock(&lock);
        }
        free(address);
        if (turn != now) continue;
        done = now;
        if (!ok) {
            memset(&fresh, 0, sizeof fresh);
            large.w = 0;
        }
        show(&fresh, &large);
    }
    return NULL;
}

/* A browser may write each cover over the last one, so the title counts too. */
void cover_want(const char *address, const char *title) {
    static bool started;
    pthread_mutex_lock(&lock);
    bool same = wanted ? address && !strcmp(wanted, address) && !strncmp(wanted_title, title, sizeof wanted_title - 1) : !address;
    if (!same) {
        free(wanted);
        wanted = address ? strdup(address) : NULL;
        snprintf(wanted_title, sizeof wanted_title, "%s", title);
        turn++;
        if (!started) {
            pthread_t thread;
            started = !pthread_create(&thread, NULL, follow_covers, NULL);
            if (started) pthread_detach(thread);
        }
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&lock);
}

CoverNote cover_note(void) {
    pthread_mutex_lock(&lock);
    CoverNote now = note;
    pthread_mutex_unlock(&lock);
    return now;
}

int widget_cover(unsigned char *out, size_t room) {
    if (room < sizeof shown.pixels) return 0;
    pthread_mutex_lock(&lock);
    memcpy(out, shown.pixels, sizeof shown.pixels);
    pthread_mutex_unlock(&lock);
    return 1;
}

int widget_large_cover(unsigned char *out, size_t room) {
    if (room < sizeof shown_large.pixels) return 0;
    pthread_mutex_lock(&lock);
    int w = (int)shown_large.w;
    if (w) memcpy(out, shown_large.pixels, (size_t)w * LARGE_H * 4);
    pthread_mutex_unlock(&lock);
    return w;
}
