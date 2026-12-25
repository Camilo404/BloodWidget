#ifndef WIDGET_ACCENT_H
#define WIDGET_ACCENT_H
#include <math.h>
#include "picture.h"

#define HUES 24
#define MIN_CHROMA 0.12f
#define MIN_SATURATION 0.6f
#define MIN_VALUE 0.78f
#define MIN_BRIGHTNESS 0.2f

static float linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float brightness(const float *c) { return 0.2126f * linear(c[0]) + 0.7152f * linear(c[1]) + 0.0722f * linear(c[2]); }
static float highest(const float *c) { return fmaxf(c[0], fmaxf(c[1], c[2])); }
static float lowest(const float *c) { return fminf(c[0], fminf(c[1], c[2])); }
static unsigned int channel(float c) { return (unsigned int)(c * 255.0f + 0.5f); }

static int hue_bin(const float *p, float most, float chroma) {
    float hue = most == p[0] ? (p[1] - p[2]) / chroma : most == p[1] ? 2.0f + (p[2] - p[0]) / chroma : 4.0f + (p[0] - p[1]) / chroma;
    return (int)((hue < 0.0f ? hue + 6.0f : hue) * (HUES / 6.0f)) % HUES;
}

static int strongest_hue(const float *weight) {
    int best = 0;
    float score = 0.0f;
    for (int b = 0; b < HUES; b++) {
        float around = weight[b] + 0.5f * (weight[(b + 1) % HUES] + weight[(b + HUES - 1) % HUES]);
        if (around > score && weight[b] > 0.0f) score = around, best = b;
    }
    return best;
}

static void make_readable(float *c) {
    float most = highest(c), saturation = (most - lowest(c)) / most;
    float scale = fmaxf(saturation, MIN_SATURATION) / saturation;
    for (int k = 0; k < 3; k++) c[k] = fminf(fmaxf(1.0f - (1.0f - c[k] / most) * scale, 0.0f), 1.0f) * fmaxf(most, MIN_VALUE);
    for (int i = 0; i < 60 && brightness(c) < MIN_BRIGHTNESS; i++) {
        int full = highest(c) >= 0.995f;
        for (int k = 0; k < 3; k++) c[k] = full ? c[k] + (1.0f - c[k]) * 0.05f : fminf(c[k] * 1.03f, 1.0f);
    }
}

static unsigned int accent_of_picture(const Cover *from) {
    float sum[HUES][3] = { 0 }, weight[HUES] = { 0 }, all = 0.0f, c[3] = { 0.86f, 0.86f, 0.86f };
    unsigned int count = from->w * from->h;
    if (!count) return 0;
    for (unsigned int i = 0; i < count; i++) {
        const unsigned char *pixel = from->pixels + i * 4;
        float p[3] = { pixel[0] / 255.0f, pixel[1] / 255.0f, pixel[2] / 255.0f };
        float most = highest(p), chroma = most - lowest(p);
        if (chroma < MIN_CHROMA) continue;
        int bin = hue_bin(p, most, chroma);
        float w = chroma * most;
        for (int k = 0; k < 3; k++) sum[bin][k] += p[k] * w;
        weight[bin] += w;
        all += w;
    }
    if (all > 0.004f * (float)count) {
        int best = strongest_hue(weight);
        for (int k = 0; k < 3; k++) c[k] = sum[best][k] / weight[best];
        make_readable(c);
    }
    return channel(c[0]) << 16 | channel(c[1]) << 8 | channel(c[2]);
}

#endif
