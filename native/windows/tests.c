#include "media/audio.c"
#include "media/cover.c"
#include "metrics/battery.c"
#include "metrics/process.c"
#include "system/release.c"
#include "system/taskbar.c"
#include "tools/reader.c"
#include "tools/picker.c"
#include <stdio.h>

static int checks, failures;

#define CHECK(what) check((what) != 0, #what, __func__, __LINE__)

static void check(int ok, const char *what, const char *where, int line) {
    checks++;
    if (ok) return;
    failures++;
    printf("failed %s (native/windows/tests.c:%d): %s\n", where, line, what);
}

static BOOL near_to(float a, float b, float slack) { return fabsf(a - b) <= slack; }

static void play_tone(float hz, float loud, unsigned int rate) {
    ring_at = 0;
    for (unsigned int i = 0; i < SPAN; i++) ring[i] = loud * sinf(TAU * hz * (float)i / (float)rate);
}

static int loudest(const float *db) {
    int best = 0;
    for (int b = 1; b < BANDS; b++) if (db[b] > db[best]) best = b;
    return best;
}

static void a_tone_lights_its_own_band(void) {
    static const float tones[] = { 200.0f, 1000.0f, 5000.0f };
    static const unsigned int rates[] = { 44100, 48000, 96000 };
    float db[BANDS];
    for (int r = 0; r < 3; r++) {
        for (int t = 0; t < 3; t++) {
            play_tone(tones[t], 1.0f, rates[r]);
            measure(rates[r], db);
            unsigned int bin = bin_of(tones[t], rates[r]);
            int b = loudest(db);
            CHECK(tables.from[b] <= bin + 1 && bin <= tables.to[b]);
            CHECK(near_to(db[b] - TREBLE_LIFT_DB * (float)b / BANDS, 0.0f, 1.6f));
        }
    }
}

static void a_quieter_tone_reads_lower_and_silence_reads_nothing(void) {
    float loud[BANDS], quiet[BANDS];
    play_tone(1000.0f, 1.0f, 48000);
    measure(48000, loud);
    play_tone(1000.0f, 0.1f, 48000);
    measure(48000, quiet);
    CHECK(near_to(loud[loudest(loud)] - quiet[loudest(quiet)], 20.0f, 0.1f));
    ZeroMemory(ring, sizeof ring);
    measure(48000, quiet);
    CHECK(quiet[loudest(quiet)] < -100.0f);
}

static void bands_stay_inside_the_spectrum(void) {
    static const unsigned int rates[] = { 8000, 44100, 48000, 192000 };
    for (int r = 0; r < 4; r++) {
        prepare_tables(rates[r]);
        for (int b = 0; b < BANDS; b++) CHECK(tables.from[b] >= 1 && tables.to[b] <= SPAN / 2);
    }
}

static void bars_rise_fast_and_fall_to_rest(void) {
    MediaSound bars = { 0 };
    float air[BANDS] = { 0 };
    float db[BANDS];
    for (int b = 0; b < BANDS; b++) db[b] = -20.0f;
    for (int i = 0; i < 20; i++) move_bars(&bars, air, db, -20.0f, 0.02f);
    CHECK(near_to(bars.level[0], 1.0f, 0.01f) && bars.peak[0] >= bars.level[0]);
    move_bars(&bars, air, NULL, -20.0f, 0.1f);
    CHECK(bars.level[0] < 0.9f && bars.peak[0] > 0.99f);
    float last = bars.peak[0], fell = 0.0f;
    for (int i = 0; i < 8; i++) move_bars(&bars, air, NULL, -20.0f, 0.02f);
    last = bars.peak[0];
    move_bars(&bars, air, NULL, -20.0f, 0.02f);
    fell = last - bars.peak[0];
    last = bars.peak[0];
    move_bars(&bars, air, NULL, -20.0f, 0.02f);
    CHECK(fell > 0.0f && last - bars.peak[0] > fell);
    for (int i = 0; i < 200; i++) move_bars(&bars, air, NULL, -20.0f, 0.02f);
    CHECK(bars.level[0] == 0.0f && bars.peak[0] == 0.0f);
    float top = -20.0f;
    for (int b = 0; b < BANDS; b++) db[b] = -120.0f;
    for (int i = 0; i < 100; i++) top = adapt_top(top, db, 1.0f);
    CHECK(top == -55.0f);
}

static void a_trace_starts_where_the_sound_rises_and_fills_the_height(void) {
    static const float tones[] = { 110.0f, 440.0f, 900.0f };
    float wave[TRACE];
    for (int t = 0; t < 3; t++) {
        float loud = QUIETEST;
        play_tone(tones[t], 0.3f, 48000);
        trace(ring, 0, &loud, wave);
        float most = 0.0f;
        for (int i = 0; i < TRACE; i++) most = fmaxf(most, fabsf(wave[i]));
        CHECK(near_to(most, 1.0f, 0.01f));
        CHECK(wave[0] >= 0.0f && wave[1] > wave[0]);
        CHECK(near_to(loud, 0.3f, 0.02f));
    }
    float loud = 1.0f;
    ZeroMemory(ring, sizeof ring);
    trace(ring, 5, &loud, wave);
    for (int i = 0; i < TRACE; i++) CHECK(wave[i] == 0.0f);
    CHECK(loud < 1.0f && loud > QUIETEST);
}

static Cover painted(unsigned int main_color, unsigned int other, UINT other_rows) {
    static Cover c;
    c.w = c.h = 64;
    for (UINT i = 0; i < c.w * c.h; i++) {
        unsigned int color = i / c.w < other_rows ? other : main_color;
        c.pixels[i * 4] = (unsigned char)(color >> 16);
        c.pixels[i * 4 + 1] = (unsigned char)(color >> 8);
        c.pixels[i * 4 + 2] = (unsigned char)color;
        c.pixels[i * 4 + 3] = 255;
    }
    return c;
}

static unsigned int accent_of(unsigned int main_color, unsigned int other, UINT other_rows) {
    Cover c = painted(main_color, other, other_rows);
    return cover_accent(&c);
}

static float brightness_of(unsigned int color) {
    float c[3] = { (float)(color >> 16 & 255) / 255.0f, (float)(color >> 8 & 255) / 255.0f, (float)(color & 255) / 255.0f };
    return brightness(c);
}

static void the_accent_is_the_strongest_color_made_readable(void) {
    unsigned int red = accent_of(0xe02020, 0, 0), few = accent_of(0x808080, 0x20c040, 8), dark = accent_of(0x000040, 0, 0);
    CHECK((red >> 16) > 200 && (red >> 8 & 255) < 90 && (red & 255) < 90);
    CHECK((few >> 8 & 255) > (few >> 16) && (few >> 8 & 255) > (few & 255));
    CHECK((dark & 255) > (dark >> 16) && brightness_of(dark) >= MIN_BRIGHTNESS - 0.01f);
    CHECK(accent_of(0x707070, 0, 0) == 0xdbdbdb && accent_of(0, 0, 0) == 0xdbdbdb);
    Cover none = { 0 };
    CHECK(cover_accent(&none) == 0);
}

static IStream *picture(int w, int h, int band) {
    DWORD row = ((DWORD)w * 3 + 3) & ~3u, size = 54 + row * (DWORD)h;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
    unsigned char *at = GlobalLock(memory);
    BITMAPFILEHEADER file = { .bfType = 0x4d42, .bfSize = size, .bfOffBits = 54 };
    BITMAPINFOHEADER info = { .biSize = sizeof info, .biWidth = w, .biHeight = h, .biPlanes = 1, .biBitCount = 24 };
    CopyMemory(at, &file, sizeof file);
    CopyMemory(at + sizeof file, &info, sizeof info);
    for (int y = band; y < h - band; y++) for (int x = 0; x < w; x++) at[54 + row * (DWORD)y + (DWORD)x * 3 + 2] = 220;
    GlobalUnlock(memory);
    IStream *stream = NULL;
    CreateStreamOnHGlobal(memory, TRUE, &stream);
    return stream;
}

static LargeCover large;

static BOOL decoded(int w, int h, int band, Cover *out) {
    IStream *stream = picture(w, h, band);
    BOOL ok = cover_decode(stream, out, &large);
    IStream_Release(stream);
    return ok;
}

static BOOL is_red(const Cover *c, UINT x, UINT y) {
    const unsigned char *p = c->pixels + (y * c->w + x) * 4;
    return p[0] > 200 && p[1] < 20 && p[2] < 20 && p[3] == 255;
}

static void covers_keep_their_useful_part(void) {
    static Cover c;
    CHECK(decoded(300, 300, 0, &c) && c.w == COVER_H && c.h == COVER_H && is_red(&c, 0, 0));
    CHECK(large.w == LARGE_H && large.h == LARGE_H && large.pixels[0] > 200 && large.pixels[LARGE_H * LARGE_H * 4 - 1] == 255);
    CHECK(decoded(200, 600, 0, &c) && c.w == COVER_H && c.h == COVER_H);
    CHECK(decoded(1000, 100, 0, &c) && c.w <= COVER_W && c.w >= COVER_W - 2 && c.h == COVER_H && large.w <= LARGE_W);
    CHECK(decoded(480, 360, 45, &c) && c.w >= COVER_W - 2 && is_red(&c, c.w / 2, 0) && is_red(&c, c.w / 2, c.h - 1));
    CHECK(decoded(480, 360, 0, &c) && c.w < COVER_W - 2);
}

static void broken_covers_are_refused(void) {
    static Cover c;
    CHECK(!decoded(8, 8, 0, &c));
    CHECK(!decoded(LARGEST_SIDE + 4, 16, 0, &c));
    IStream *empty = NULL;
    CreateStreamOnHGlobal(NULL, TRUE, &empty);
    CHECK(!cover_decode(empty, &c, &large));
    IStream_Release(empty);
}

static ProcessEntry process(WCHAR *name) {
    return (ProcessEntry){ .name = name, .name_bytes = (USHORT)(wcslen(name) * 2), .id = (HANDLE)8, .created = 5, .user = 70, .kernel = 30 };
}

static void processes_are_grouped_by_program(void) {
    Program all[3];
    unsigned int count = 0;
    ProcessEntry a = process(L"zen.exe"), b = process(L"Zen.EXE"), c = process(L"zenith.exe");
    CHECK(program_of(all, &count, &a) == program_of(all, &count, &b) && count == 1);
    CHECK(program_of(all, &count, &c) == &all[1] && count == 2 && all[1].len == 6);
    Spent before = { (HANDLE)8, 5, 60 }, reused = { (HANDLE)8, 4, 60 };
    CHECK(spent_since(&(Sampled){ &before, 1, 0 }, &a) == 40 && spent_since(&(Sampled){ &reused, 1, 0 }, &a) == 100);
}

static void long_names_are_cut_whole(void) {
    unsigned char out[48];
    CHECK(write_name(&(Program){ .name = L"zen.exe", .len = 3 }, out, sizeof out) == 3 && !memcmp(out, "zen", 3));
    CHECK(write_name(&(Program){ .name = L"averyveryverylongname", .len = 21 }, out, sizeof out) == 16 && !memcmp(out, "averyveryvery\xe2\x80\xa6", 16));
    CHECK(write_name(&(Program){ .name = L"twelveletter\xd83d\xde00rest", .len = 18 }, out, sizeof out) == 15 && !memcmp(out, "twelveletter\xe2\x80\xa6", 15));
}

static void a_release_is_read_from_its_address(void) {
    ReleaseNumber n = { -1, -1, -1 };
    CHECK(release_in(L"https://github.com/Camilo404/BloodWidget/releases/tag/v1.20.3", &n) && n.major == 1 && n.minor == 20 && n.patch == 3);
    CHECK(!release_in(L"https://github.com/Camilo404/BloodWidget/releases", &n));
    CHECK(!release_in(L"https://github.com/x/y/releases/tag/v2.0", &n) && !release_in(L"https://github.com/x/y/releases/tag/v2.0.0-beta", &n));
    CHECK(!release_in(L"https://github.com/x/y/releases/tag/v2.-1.0", &n) && !release_in(L"", &n) && n.major == 1);
    CHECK(percent_of(0, 1000) == 1 && percent_of(500, 1000) == 50 && percent_of(1000, 1000) == 99);
    CHECK(percent_of(SETUP_LIMIT - 1, SETUP_LIMIT) == 99 && percent_of(5, 0) == 1);
    CHECK(!is_installed());
}

static void the_taskbar_is_free_between_its_buttons(void) {
    Span gaps[MOST_GAPS];
    Span middle[] = { { 1325, 1457 }, { 2338, 2560 }, { 1104, 1149 }, { 1149, 1325 } };
    CHECK(gaps_between(middle, 4, (Span){ 0, 2560 }, gaps) == 2);
    CHECK(gaps[0].from == 0 && gaps[0].to == 1104 && gaps[1].from == 1457 && gaps[1].to == 2338);
    Span nested[] = { { 0, 900 }, { 100, 200 }, { 950, 2560 } };
    CHECK(gaps_between(nested, 3, (Span){ 0, 2560 }, gaps) == 0);
    Span many[] = { { 200, 210 }, { 400, 410 }, { 600, 610 }, { 800, 810 }, { 1000, 1010 } };
    CHECK(gaps_between(many, 5, (Span){ 0, 1200 }, gaps) == MOST_GAPS);
}

static void the_taskbar_is_all_free_until_it_is_read(void) {
    Taskbar bar;
    RECT at;
    HWND window = taskbar_window();
    ZeroMemory(&bar, sizeof bar);
    BOOL here = window && lies_at_bottom(window, &at);
    CHECK(guess_taskbar(&bar) == here);
    CHECK(!here || (bar.count == 1 && bar.gaps[0].from == at.left && bar.gaps[0].to == at.right));
}

static void the_battery_tells_its_charge_and_its_time(void) {
    BatteryReading b;
    SYSTEM_BATTERY_STATE state = { .MaxCapacity = 50000, .RemainingCapacity = 20000, .Rate = 20000 };
    battery_from(&(SYSTEM_POWER_STATUS){ .ACLineStatus = 0, .BatteryFlag = 0, .BatteryLifePercent = 40, .BatteryLifeTime = 7800 }, &state, &b);
    CHECK(!b.missing && b.power == POWER_BATTERY && b.level == 40.0f && near_to(b.minutes, 130.0f, 0.01f));
    battery_from(&(SYSTEM_POWER_STATUS){ .ACLineStatus = 1, .BatteryFlag = 8, .BatteryLifePercent = 40, .BatteryLifeTime = SECONDS_UNKNOWN }, &state, &b);
    CHECK(b.power == POWER_CHARGING && near_to(b.minutes, 90.0f, 0.01f));
    state.Rate = 0x80000000;
    battery_from(&(SYSTEM_POWER_STATUS){ .ACLineStatus = 1, .BatteryFlag = 8, .BatteryLifePercent = NOT_KNOWN, .BatteryLifeTime = SECONDS_UNKNOWN }, &state, &b);
    CHECK(!b.missing && b.level == NO_READING && b.minutes == NO_READING);
    battery_from(&(SYSTEM_POWER_STATUS){ .ACLineStatus = 1, .BatteryFlag = 1, .BatteryLifePercent = 100, .BatteryLifeTime = SECONDS_UNKNOWN }, &state, &b);
    CHECK(b.power == POWER_PLUGGED && b.level == 100.0f && b.minutes == NO_READING);
    battery_from(&(SYSTEM_POWER_STATUS){ .ACLineStatus = 0, .BatteryFlag = 4, .BatteryLifePercent = 4, .BatteryLifeTime = SECONDS_UNKNOWN }, &state, &b);
    CHECK(b.power == POWER_BATTERY && b.minutes == NO_READING);
    for (int flag = FLAG_NONE; flag <= NOT_KNOWN; flag += NOT_KNOWN - FLAG_NONE) {
        battery_from(&(SYSTEM_POWER_STATUS){ .ACLineStatus = 1, .BatteryFlag = (BYTE)flag, .BatteryLifePercent = NOT_KNOWN }, &state, &b);
        CHECK(b.missing && b.level == NO_READING);
    }
}

static void a_color_is_named_as_the_web_does(void) {
    wchar_t name[8];
    color_name(0xffd4213d, name);
    CHECK(!wcscmp(name, L"#D4213D"));
    color_name(0x00000a, name);
    CHECK(!wcscmp(name, L"#00000A"));
}

static void the_lens_stays_on_its_screen(void) {
    RECT screen = { -1920, 0, 0, 1080 };
    int outside = 0, covering = 0;
    for (int x = screen.left; x < screen.right; x += 37) {
        for (int y = screen.top; y < screen.bottom; y += 41) {
            RECT at = lens_at((POINT){ x, y }, screen, 144);
            if (at.left < screen.left || at.top < screen.top || at.right > screen.right || at.bottom > screen.bottom) outside++;
            if (PtInRect(&at, (POINT){ x, y })) covering++;
        }
    }
    CHECK(!outside && !covering);
    for (int scale = 96; scale <= 288; scale += 24) {
        RECT at = lens_at((POINT){ -900, 500 }, screen, scale);
        CHECK((at.right - at.left) % CELLS == 0);
    }
}

static void a_drag_goes_any_way(void) {
    RECT r = dragged((POINT){ 90, 10 }, (POINT){ 20, 60 });
    CHECK(r.left == 20 && r.top == 10 && r.right == 90 && r.bottom == 60);
    CHECK(large_enough(r) && !large_enough(dragged((POINT){ 5, 5 }, (POINT){ 80, 7 })));
}

static void a_small_text_is_enlarged_with_a_margin(void) {
    DWORD px[6] = { 0x101010, 0x303030, 0xabcdef, 0x505050, 0x707070, 0xabcdef };
    int w, h;
    DWORD *out = enlarge((Pixels){ px, 3, 2, 2 }, &w, &h);
    CHECK(out && w == 4 + 2 * MARGIN && h == 4 + 2 * MARGIN);
    if (!out) return;
    const DWORD *at = out + MARGIN * w + MARGIN;
    CHECK(out[0] == 0xff101010 && at[0] == 0xff101010 && at[1] == 0xff202020 && at[2] == 0xff303030 && at[3] == 0xff303030);
    CHECK(at[w] == 0xff303030 && at[w + 1] == 0xff404040 && at[3 * w + 3] == 0xff707070);
    free(out);
}

static void lines_are_joined_and_never_overflow(void) {
    wchar_t out[12] = L"";
    int at = add_line(out, 0, 12, L"uno", 3);
    at = add_line(out, at, 12, L"", 0);
    at = add_line(out, at, 12, L"dos", 3);
    CHECK(at == 8 && !wcscmp(out, L"uno\r\ndos") && letters_in(out) == 6);
    CHECK(add_line(out, at, 12, L"tres", 4) == 8 && !wcscmp(out, L"uno\r\ndos"));
}

static void drawn_text_is_read(void) {
    Sheet s = { 0 };
    wchar_t out[256];
    RECT all = { 0, 0, 360, 80 };
    CHECK(open_sheet(&s, all.right, all.bottom));
    HFONT font = CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    HGDIOBJ before = SelectObject(s.dc, font);
    fill(s.dc, all, RGB(255, 255, 255));
    DrawTextW(s.dc, L"Blood widget 2026\nsecond line", -1, &all, 0);
    GdiFlush();
    int n = read_text((Pixels){ s.px, all.right, all.right, all.bottom }, out, 256);
    if (n == NO_READER) printf("native: no text reader here, skipped\n");
    else CHECK(wcsstr(out, L"2026") && wcsstr(out, L"\r\n") && wcsstr(out, L"line") && n == letters_in(out));
    fill(s.dc, all, RGB(255, 255, 255));
    GdiFlush();
    CHECK(read_text((Pixels){ s.px, all.right, all.right, all.bottom }, out, 256) <= 0 && !out[0]);
    SelectObject(s.dc, before);
    DeleteObject(font);
    close_sheet(&s);
}

int main(void) {
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 2;
    a_tone_lights_its_own_band();
    a_quieter_tone_reads_lower_and_silence_reads_nothing();
    bands_stay_inside_the_spectrum();
    bars_rise_fast_and_fall_to_rest();
    a_trace_starts_where_the_sound_rises_and_fills_the_height();
    the_accent_is_the_strongest_color_made_readable();
    covers_keep_their_useful_part();
    broken_covers_are_refused();
    processes_are_grouped_by_program();
    long_names_are_cut_whole();
    a_release_is_read_from_its_address();
    the_taskbar_is_free_between_its_buttons();
    the_taskbar_is_all_free_until_it_is_read();
    the_battery_tells_its_charge_and_its_time();
    a_color_is_named_as_the_web_does();
    the_lens_stays_on_its_screen();
    a_drag_goes_any_way();
    a_small_text_is_enlarged_with_a_margin();
    lines_are_joined_and_never_overflow();
    drawn_text_is_read();
    printf("native: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
