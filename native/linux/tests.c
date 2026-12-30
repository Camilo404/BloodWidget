#include "../shared/spectrum.h"
#include "meters.c"
#include "battery.c"
#include "cover.c"
#include "json.c"
#include "hypr.c"
#include "clients.c"
#include "release.c"
#include "meters.h"
#include <stdio.h>
#include <sys/stat.h>

static int checks, failures;

#define CHECK(what) check((what) != 0, #what, __func__, __LINE__)

static void check(int ok, const char *what, const char *where, int line) {
    checks++;
    if (ok) return;
    failures++;
    printf("failed %s (native/linux/tests.c:%d): %s\n", where, line, what);
}

static double clock_ms;
double now_ms(void) { return clock_ms; }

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

#define INTEL_CARD "0000:00:02.0"

static const char I915[] =
    "pos:\t0\nflags:\t02100002\ndrm-driver:\ti915\ndrm-client-id:\t7\ndrm-pdev:\t0000:00:02.0\n"
    "drm-total-system0:\t96 MiB\ndrm-shared-system0:\t32 MiB\ndrm-active-system0:\t0\ndrm-resident-system0:\t64 MiB\n"
    "drm-engine-render:\t%llu ns\ndrm-engine-copy:\t0 ns\ndrm-engine-video:\t%llu ns\ndrm-engine-capacity-video:\t2\n";
static const char XE[] =
    "drm-driver:\txe\ndrm-client-id:\t9\ndrm-pdev:\t0000:03:00.0\ndrm-resident-vram0:\t2048 KiB\n"
    "drm-cycles-rcs:\t%llu\ndrm-total-cycles-rcs:\t%llu\ndrm-cycles-ccs:\t0\ndrm-total-cycles-ccs:\t100\ndrm-engine-capacity-ccs:\t4\n";

static void programs_tell_what_they_use_of_the_card(void) {
    char text[1024];
    Client c;
    snprintf(text, sizeof text, I915, 5000ull, 70ull);
    CHECK(client_in(text, INTEL_CARD, &c) && c.id == 7 && c.engine_count == 3 && c.bytes == 48ull << 20);
    CHECK(!strcmp(c.engines[0].name, "render") && c.engines[0].busy == 5000 && c.engines[2].busy == 70 && c.engines[2].count == 2);
    CHECK(!client_in(text, "0000:03:00.0", &c));
    snprintf(text, sizeof text, XE, 25ull, 100ull);
    CHECK(client_in(text, "0000:03:00.0", &c) && c.id == 9 && c.engines[0].busy == 25 && c.engines[0].all == 100 && c.bytes == 2ull << 20);
    static const char *const damaged[] = { "", "\n\n", "drm-", "drm-pdev:", "drm-pdev:\t0000:00:02.0", "drm-client-id:\t1\n", "drm-engine-:\t1 ns\ndrm-engine-a-name-that-is-too-long:\t1" };
    for (size_t i = 0; i < sizeof damaged / sizeof *damaged; i++) CHECK(!client_in(damaged[i], INTEL_CARD, &c));
}

static void write_client(const char *proc, int id, int file, const char *target, const char *text) {
    char path[256];
    snprintf(path, sizeof path, "%s/%d", proc, id);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/%d/fd", proc, id);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/%d/fdinfo", proc, id);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/%d/fd/%d", proc, id, file);
    unlink(path);
    CHECK(symlink(target, path) == 0);
    snprintf(path, sizeof path, "%s/%d/fdinfo/%d", proc, id, file);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static void the_card_is_as_busy_as_its_busiest_engine(void) {
    char proc[] = "/tmp/widget-tests-XXXXXX", text[1024], other[1024], clean[64];
    CHECK(mkdtemp(proc) != NULL);
    Clients last = { 0 }, now = { 0 };
    clock_ms = 1000.0;
    snprintf(text, sizeof text, I915, 1000000000ull, 0ull);
    write_client(proc, 10, 3, "/dev/dri/renderD128", text);
    write_client(proc, 10, 4, "/dev/dri/renderD128", text);
    write_client(proc, 11, 3, "/dev/dri/card0", text);
    write_client(proc, 12, 3, "/tmp/file", "drm-pdev:\t0000:00:02.0\ndrm-client-id:\t99\n");
    snprintf(other, sizeof other, XE, 0ull, 100ull);
    write_client(proc, 13, 3, "/dev/dri/renderD129", other);
    CHECK(clients_of(proc, INTEL_CARD, &last) && last.count == 1);
    clock_ms = 2000.0;
    snprintf(text, sizeof text, I915, 1300000000ull, 1000000000ull);
    for (int id = 10; id < 12; id++) write_client(proc, id, 3, "/dev/dri/renderD128", text);
    write_client(proc, 10, 4, "/dev/dri/renderD128", text);
    CHECK(clients_of(proc, INTEL_CARD, &now) && now.count == 1);
    CHECK(near_to(use_between(&last, &now), 50.0f, 0.01f));
    Clients spare = last;
    last = now;
    now = spare;
    clock_ms = 3000.0;
    snprintf(text, sizeof text, I915, 1200000000ull, 1000000000ull);
    for (int id = 10; id < 12; id++) write_client(proc, id, 3, "/dev/dri/renderD128", text);
    write_client(proc, 10, 4, "/dev/dri/renderD128", text);
    CHECK(clients_of(proc, INTEL_CARD, &now) && use_between(&last, &now) == 0.0f && now.items[0].engines[0].busy == 1300000000ull);
    CHECK(clients_of(proc, "0000:03:00.0", &last) && last.count == 1);
    snprintf(other, sizeof other, XE, 30ull, 200ull);
    write_client(proc, 13, 3, "/dev/dri/renderD129", other);
    CHECK(clients_of(proc, "0000:03:00.0", &now) && near_to(use_between(&last, &now), 30.0f, 0.01f));
    CHECK(!clients_of("/nowhere", INTEL_CARD, &now));
    free(last.items);
    free(now.items);
    clock_ms = 0.0;
    snprintf(clean, sizeof clean, "rm -r %s", proc);
    CHECK(system(clean) == 0);
}

static void write_supply(const char *root, const char *name, const char *const facts[][2], int count) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s", root, name);
    mkdir(path, 0700);
    for (int i = 0; i < count; i++) {
        snprintf(path, sizeof path, "%s/%s/%s", root, name, facts[i][0]);
        FILE *f = fopen(path, "w");
        CHECK(f != NULL);
        if (!f) continue;
        fprintf(f, "%s\n", facts[i][1]);
        fclose(f);
    }
}

static void the_battery_tells_its_charge_and_its_time(void) {
    char root[] = "/tmp/widget-power-XXXXXX", clean[64];
    BatteryReading b;
    CHECK(mkdtemp(root) != NULL);
    write_supply(root, "AC", (const char *const[][2]){ { "type", "Mains" }, { "online", "1" } }, 2);
    write_supply(root, "mouse", (const char *const[][2]){ { "type", "Battery" }, { "scope", "Device" }, { "capacity", "5" } }, 3);
    write_supply(root, "BAT9", (const char *const[][2]){ { "type", "Battery" }, { "present", "0" } }, 2);
    battery_in(root, &b);
    CHECK(b.missing && b.level == NO_READING);
    write_supply(root, "BAT0", (const char *const[][2]){ { "type", "Battery" }, { "present", "1" }, { "capacity", "41" }, { "status", "Discharging" },
        { "charge_now", "2000000" }, { "charge_full", "5000000" }, { "current_now", "-1000000" } }, 7);
    battery_in(root, &b);
    CHECK(!b.missing && b.power == POWER_BATTERY && b.level == 41.0f && near_to(b.minutes, 120.0f, 0.01f));
    write_supply(root, "BAT0", (const char *const[][2]){ { "status", "Charging" } }, 1);
    battery_in(root, &b);
    CHECK(b.power == POWER_CHARGING && near_to(b.minutes, 180.0f, 0.01f));
    write_supply(root, "BAT1", (const char *const[][2]){ { "type", "Battery" }, { "capacity", "100" }, { "status", "Not charging" },
        { "charge_now", "5000000" }, { "charge_full", "5000000" } }, 5);
    battery_in(root, &b);
    CHECK(b.power == POWER_CHARGING && near_to(b.level, 70.0f, 0.01f));
    write_supply(root, "BAT0", (const char *const[][2]){ { "status", "Full" } }, 1);
    battery_in(root, &b);
    CHECK(b.power == POWER_PLUGGED && b.minutes == NO_READING);
    battery_in("/nowhere", &b);
    CHECK(b.missing);
    snprintf(clean, sizeof clean, "rm -r %s", root);
    CHECK(system(clean) == 0);
}

#define SHA "6d91b2f318ef5f42e03a3d1b057afbf5eef668deba6d8d17e8c84ae4e35e51fb"
#define ASSET(name, size, digest) "{\"url\":\"https://x/1\",\"name\":\"" name "\",\"uploader\":{\"name\":\"y.deb\"},\"size\":" size ",\"digest\":" digest "}"
#define DETAILS_OF(assets) "{\"name\":\"BloodWidget 1.2.3\",\"author\":{\"id\":1},\"assets\":[" assets "],\"body\":\"a \\\"b\\\"\"}"

static void a_release_is_read_from_its_address(void) {
    ReleaseNumber n = { -1, -1, -1 };
    CHECK(release_in("https://github.com/Camilo404/BloodWidget/releases/tag/v1.20.3", &n) && n.major == 1 && n.minor == 20 && n.patch == 3);
    CHECK(!release_in("https://github.com/x/y/releases/tag/v2.0", &n) && !release_in("https://github.com/x/y/releases/tag/v2.0.0-beta", &n));
    CHECK(!release_in("https://github.com/x/y/releases/tag/v2.-1.0", &n) && !release_in("", &n) && n.major == 1);
}

static void each_system_takes_its_own_package(void) {
    Asset a;
    static const char text[] = DETAILS_OF(ASSET("widget.exe", "9", "\"sha256:" SHA "\"") "," ASSET("blood-widget-1.2.3-1-x86_64.pkg.tar.zst", "3716389", "\"sha256:" SHA "\"")
        "," ASSET("blood-widget_1.2.3-1_amd64.deb", "5", "null"));
    CHECK(packager_for("omarchy", "arch") == &packagers[0] && packager_for("arch", NULL) == &packagers[0]);
    CHECK(packager_for("fedora", NULL) == &packagers[1] && packager_for("rocky", "rhel centos fedora") == &packagers[1]);
    CHECK(packager_for("linuxmint", "ubuntu debian") == &packagers[2]);
    CHECK(!packager_for("nixos", "") && !packager_for(NULL, NULL) && !packager_for("archer", "fedoras"));
    CHECK(asset_in(text, ".pkg.tar.zst", &a) && a.size == 3716389.0 && !strcmp(a.sha, SHA) && !strcmp(a.name, "blood-widget-1.2.3-1-x86_64.pkg.tar.zst"));
    CHECK(!asset_in(text, ".deb", &a) && !asset_in(text, ".rpm", &a) && !asset_in("", ".rpm", &a) && !asset_in("{\"assets\":[]}", ".rpm", &a));
    CHECK(!asset_in(DETAILS_OF(ASSET("blood-widget/../x.rpm", "5", "\"sha256:" SHA "\"")), ".rpm", &a));
    CHECK(!asset_in(DETAILS_OF(ASSET("blood-widget.rpm", "5", "\"sha256:abc\"")), ".rpm", &a));
    CHECK(!asset_in(DETAILS_OF(ASSET("blood-widget.rpm", "999999999", "\"sha256:" SHA "\"")), ".rpm", &a));
}

static void only_a_program_that_loads_takes_the_place(void) {
    char folder[] = "/tmp/widget-update-XXXXXX", program[64], fresh[64], clean[64];
    CHECK(mkdtemp(folder) != NULL);
    snprintf(program, sizeof program, "%s/" PROGRAM, folder);
    snprintf(fresh, sizeof fresh, "%s/fresh", folder);
    CHECK(g_file_set_contents_full(program, "old", 3, G_FILE_SET_CONTENTS_NONE, 0755, NULL) && g_file_set_contents(fresh, "not a program", 13, NULL));
    CHECK(loads("/bin/sh") && !loads(fresh) && !loads("/nowhere"));
    CHECK(can_replace(program) && !can_replace(fresh) && !can_replace("/nowhere/" PROGRAM));
    CHECK(replace_program("/bin/sh", program) && !access(program, X_OK) && loads(program));
    CHECK(!replace_program("/nowhere", program) && loads(program));
    CHECK(percent_of(0.0, 50.0) == 1 && percent_of(25.0, 50.0) == 50 && percent_of(50.0, 50.0) == 99);
    snprintf(clean, sizeof clean, "rm -r %s", folder);
    CHECK(system(clean) == 0);
}

int main(void) {
    a_tone_lights_its_own_band();
    monitors_are_measured_without_their_scale();
    damaged_answers_hold_nothing();
    only_a_real_full_screen_covers();
    use_is_what_changed_between_two_readings();
    covers_keep_their_useful_part();
    broken_covers_are_refused();
    programs_tell_what_they_use_of_the_card();
    the_card_is_as_busy_as_its_busiest_engine();
    the_battery_tells_its_charge_and_its_time();
    a_release_is_read_from_its_address();
    each_system_takes_its_own_package();
    only_a_program_that_loads_takes_the_place();
    printf("%d native checks, %d failed\n", checks, failures);
    return failures != 0;
}
