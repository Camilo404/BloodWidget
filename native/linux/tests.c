#include "../shared/spectrum.h"
#include "meters.c"
#include "cover.c"
#include "hypr.c"
#include "meters.h"
#include <stdio.h>

static int checks, failures;

#define CHECK(what) check((what) != 0, #what, __func__, __LINE__)

static void check(int ok, const char *what, const char *where, int line) {
    checks++;
    if (ok) return;
    failures++;
    printf("failed %s (native/linux/tests.c:%d): %s\n", where, line, what);
}

double now_ms(void) { return 0.0; }

static bool near_to(float a, float b, float slack) { return fabsf(a - b) <= slack; }

static void a_tone_lights_its_own_band(void) {
    float db[BANDS];
    for (unsigned int i = 0; i < SPAN; i++) ring[i] = sinf(TAU * 1000.0f * (float)i / 48000.0f);
    measure(48000, db);
    int best = 0;
    for (int b = 1; b < BANDS; b++) if (db[b] > db[best]) best = b;
    unsigned int bin = bin_of(1000.0f, 48000);
    CHECK(tables.from[best] <= bin + 1 && bin <= tables.to[best]);
    MediaSound bars = { 0 };
    float air[BANDS] = { 0 }, loud = QUIETEST;
    move_bars(&bars, air, db, adapt_top(-20.0f, db, 0.02f), 0.5f);
    trace(ring, 0, &loud, bars.wave);
    CHECK(bars.level[best] > 0.5f && bars.level[best] <= 1.0f && loud > QUIETEST);
}

static const char TWO_MONITORS[] =
    "[{\n \"id\": 0, \"name\": \"eDP-1\", \"description\": \"a \\\"b\\\" {c], d\", \"width\": 1920, \"height\": 1080, \"x\": 0, \"y\": 0,"
    " \"activeWorkspace\": { \"id\": 3, \"name\": \"3\" }, \"reserved\": [0, 25, 0, 0], \"scale\": 1.25, \"transform\": 0, \"disabled\": false,"
    " \"availableModes\": [\"1920x1080@144.00Hz\"] },"
    " { \"id\": 1, \"width\": 2560, \"height\": 1440, \"x\": -1440, \"y\": -100, \"activeWorkspace\": { \"id\": 7 }, \"reserved\": [10, 0, 0, 40], \"scale\": 1.00, \"transform\": 1 },"
    " { \"id\": 2, \"width\": 800, \"height\": 600, \"scale\": 1.00, \"disabled\": true }]";

static void monitors_are_measured_without_their_scale(void) {
    Monitor m[MOST_MONITORS];
    CHECK(monitors_in(TWO_MONITORS, m) == 2);
    CHECK(m[0].whole.right == 1536 && m[0].whole.bottom == 864 && m[0].free.top == 25 && m[0].free.bottom == 864);
    CHECK(m[0].workspace == 3 && near_to(m[0].scale, 1.25f, 0.001f));
    CHECK(m[1].whole.left == -1440 && m[1].whole.right == 0 && m[1].whole.bottom == 2460);
    CHECK(m[1].free.left == -1430 && m[1].free.bottom == 2420 && m[1].workspace == 7);
}

static void damaged_answers_hold_nothing(void) {
    Monitor m[MOST_MONITORS];
    static const char *const damaged[] = { "", "unknown request", "[]", "[{", "[{\"width\"", "[{\"width\": 1920, \"height\": ", "{}" };
    for (size_t i = 0; i < sizeof damaged / sizeof *damaged; i++) CHECK(monitors_in(damaged[i], m) == 0);
}

static void only_a_real_full_screen_covers(void) {
    static const char spaces[] = "[{\"id\": 1, \"hasfullscreen\": true}, {\"id\": 2, \"hasfullscreen\": false}]";
    CHECK(full_screen_in(spaces, "[{\"workspace\": {\"id\": 1}, \"fullscreen\": 2}]", 1));
    CHECK(!full_screen_in(spaces, "[{\"workspace\": {\"id\": 1}, \"fullscreen\": 1}]", 1));
    CHECK(!full_screen_in(spaces, "[{\"workspace\": {\"id\": 1}, \"fullscreen\": 2}]", 2));
}

static void use_is_what_changed_between_two_readings(void) {
    unsigned long long last[2] = { 0 };
    CHECK(cpu_between("cpu  100 0 100 700 100 0 0 0 0 0\n", last) == NO_READING);
    CHECK(near_to(cpu_between("cpu  150 0 125 720 105 0 0 0 0 0\n", last), 75.0f, 0.01f));
    CHECK(cpu_between("cpu  150 0 125 700 105 0 0 0 0 0\n", last) == NO_READING);
    CHECK(cpu_between("intr 5", last) == NO_READING);
    float used = 0.0f, total = 0.0f;
    memory_in("MemTotal:       16777216 kB\nMemFree: 1 kB\nMemAvailable:    4194304 kB\n", &used, &total);
    CHECK(near_to(total, 16.0f, 0.001f) && near_to(used, 12.0f, 0.001f));
}

static bool decode(const GdkPixbuf *p, Cover *cover, LargeCover *large) {
    gchar *bytes = NULL;
    gsize size = 0;
    bool ok = gdk_pixbuf_save_to_buffer((GdkPixbuf *)p, &bytes, &size, "png", NULL, NULL) && cover_decode((unsigned char *)bytes, size, cover, large);
    g_free(bytes);
    return ok;
}

static void covers_keep_their_useful_part(void) {
    static Cover cover;
    static LargeCover large;
    GdkPixbuf *p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, 480, 360);
    gdk_pixbuf_fill(p, 0x000000ff);
    GdkPixbuf *middle = gdk_pixbuf_new_subpixbuf(p, 0, 45, 480, 270);
    gdk_pixbuf_fill(middle, 0xe02040ff);
    CHECK(decode(p, &cover, &large));
    CHECK(cover.w >= COVER_W - 2 && cover.h == COVER_H && large.w <= LARGE_W && large.w >= LARGE_W - 8);
    CHECK(cover.pixels[0] > 200 && cover.pixels[1] < 60 && cover.pixels[3] == 255);
    unsigned int accent = accent_of_picture(&cover);
    CHECK(accent != 0);
    g_object_unref(middle);
    g_object_unref(p);
    p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, true, 8, 300, 300);
    gdk_pixbuf_fill(p, 0x2060e0ff);
    CHECK(decode(p, &cover, &large) && cover.w == COVER_H && large.w == LARGE_H);
    g_object_unref(p);
}

static void broken_covers_are_refused(void) {
    static Cover cover;
    static LargeCover large;
    CHECK(!cover_decode((const unsigned char *)"not a picture", 13, &cover, &large));
    GdkPixbuf *p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, 8, 8);
    CHECK(!decode(p, &cover, &large));
    g_object_unref(p);
    Answer a = fetch("ftp://example.com/a.png");
    CHECK(!a.size);
    a = fetch("file:///dev/zero");
    CHECK(!a.size);
    a = fetch("data:image/png;base64,aGk=");
    CHECK(a.size == 2 && !memcmp(a.bytes, "hi", 2));
    free(a.bytes);
}

int main(void) {
    a_tone_lights_its_own_band();
    monitors_are_measured_without_their_scale();
    damaged_answers_hold_nothing();
    only_a_real_full_screen_covers();
    use_is_what_changed_between_two_readings();
    covers_keep_their_useful_part();
    broken_covers_are_refused();
    printf("%d native checks, %d failed\n", checks, failures);
    return failures != 0;
}
