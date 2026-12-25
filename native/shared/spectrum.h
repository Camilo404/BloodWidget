#ifndef WIDGET_SPECTRUM_H
#define WIDGET_SPECTRUM_H
#include <math.h>
#include <stddef.h>
#include <string.h>

#define BANDS 32
#define SPAN 2048
#define TAU 6.2831853f
#define LOWEST_HZ 45.0f
#define PITCH_RANGE 300.0f
#define TREBLE_LIFT_DB 14.0f
#define SHOWN_DB 38.0f
#define TRACE 128
#define TRACE_STEP 8
#define QUIETEST 0.02f

typedef struct { float level[BANDS], peak[BANDS], wave[TRACE]; } MediaSound;

static float ring[SPAN];
static unsigned int ring_at;

typedef struct {
    unsigned int rate;
    unsigned int from[BANDS], to[BANDS];
    float window[SPAN], cosine[SPAN / 2], sine[SPAN / 2];
} Tables;

static Tables tables;

static unsigned int larger(unsigned int a, unsigned int b) { return a > b ? a : b; }

static unsigned int bin_of(float hz, unsigned int rate) { return (unsigned int)(hz * SPAN / (float)rate + 0.5f); }

static float band_edge(int band) { return LOWEST_HZ * powf(PITCH_RANGE, (float)band / BANDS); }

static void prepare_tables(unsigned int rate) {
    if (tables.rate == rate) return;
    tables.rate = rate;
    for (unsigned int i = 0; i < SPAN; i++) tables.window[i] = 0.5f - 0.5f * cosf(TAU * (float)i / (SPAN - 1));
    for (unsigned int i = 0; i < SPAN / 2; i++) {
        float angle = -TAU * (float)i / SPAN;
        tables.cosine[i] = cosf(angle);
        tables.sine[i] = sinf(angle);
    }
    for (int b = 0; b < BANDS; b++) {
        unsigned int from = larger(bin_of(band_edge(b), rate), 1);
        unsigned int to = larger(bin_of(band_edge(b + 1), rate), from + 1);
        tables.from[b] = from;
        tables.to[b] = to < SPAN / 2 ? to : SPAN / 2;
    }
}

static void transform(float *re, float *im) {
    for (unsigned int i = 1, j = 0; i < SPAN; i++) {
        unsigned int bit = SPAN >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float a = re[i], b = im[i];
            re[i] = re[j], im[i] = im[j], re[j] = a, im[j] = b;
        }
    }
    for (unsigned int half = 1, stride = SPAN / 2; half < SPAN; half <<= 1, stride >>= 1) {
        for (unsigned int start = 0; start < SPAN; start += 2 * half) {
            for (unsigned int k = 0; k < half; k++) {
                unsigned int i = start + k, o = i + half;
                float c = tables.cosine[k * stride], s = tables.sine[k * stride];
                float a = re[o] * c - im[o] * s, b = re[o] * s + im[o] * c;
                re[o] = re[i] - a, im[o] = im[i] - b, re[i] += a, im[i] += b;
            }
        }
    }
}

static void measure(unsigned int rate, float *db) {
    static float re[SPAN], im[SPAN];
    prepare_tables(rate);
    for (unsigned int i = 0; i < SPAN; i++) re[i] = ring[(ring_at + i) & (SPAN - 1)] * tables.window[i];
    memset(im, 0, sizeof im);
    transform(re, im);
    for (int b = 0; b < BANDS; b++) {
        float most = 0.0f;
        for (unsigned int i = tables.from[b]; i < tables.to[b]; i++) most = fmaxf(most, re[i] * re[i] + im[i] * im[i]);
        db[b] = 10.0f * log10f(most / (SPAN * SPAN / 16.0f) + 1e-12f) + TREBLE_LIFT_DB * (float)b / BANDS;
    }
}

static float adapt_top(float top, const float *db, float dt) {
    float most = -90.0f;
    for (int b = 0; b < BANDS; b++) most = fmaxf(most, db[b]);
    return most > top ? top + (most - top) * 0.3f : fmaxf(top - 3.0f * dt, -55.0f);
}

#define HOLD_S 0.25f
#define GRAVITY 2.4f

static void move_bars(MediaSound *bars, float *air, const float *db, float top, float dt) {
    for (int b = 0; b < BANDS; b++) {
        float goal = db ? fminf(fmaxf((db[b] - top + SHOWN_DB) / SHOWN_DB, 0.0f), 1.0f) : 0.0f;
        float level = bars->level[b];
        bars->level[b] = goal > level ? level + (goal - level) * 0.6f : fmaxf(goal, level - 1.8f * dt);
        air[b] += dt;
        float peak = bars->peak[b] - GRAVITY * fmaxf(air[b] - HOLD_S, 0.0f) * dt;
        if (peak <= bars->level[b]) {
            peak = bars->level[b];
            air[b] = 0.0f;
        }
        bars->peak[b] = peak;
    }
}

static void trace(const float *sound, unsigned int at, float *loud, float *wave) {
    unsigned int from = SPAN - TRACE * TRACE_STEP;
    float most = QUIETEST;
    for (unsigned int i = from; i > 1; i--) {
        if (sound[(at + i - 1) & (SPAN - 1)] <= 0.0f && sound[(at + i) & (SPAN - 1)] > 0.0f) {
            from = i;
            break;
        }
    }
    for (unsigned int i = 0; i < TRACE; i++) {
        float sum = 0.0f;
        for (unsigned int k = 0; k < TRACE_STEP; k++) sum += sound[(at + from + i * TRACE_STEP + k) & (SPAN - 1)];
        wave[i] = sum / TRACE_STEP;
        most = fmaxf(most, fabsf(wave[i]));
    }
    *loud = most > *loud ? most : *loud + (most - *loud) * 0.03f;
    for (unsigned int i = 0; i < TRACE; i++) wave[i] = fminf(fmaxf(wave[i] / *loud, -1.0f), 1.0f);
}

#endif
