#define COBJMACROS
#include "cover.h"
#include <wincodec.h>
#include <math.h>

#define HUES 24
#define DARK_LEVEL 24
#define LARGEST_SIDE 4096
#define MIN_CHROMA 0.12f
#define MIN_SATURATION 0.6f
#define MIN_VALUE 0.78f
#define MIN_BRIGHTNESS 0.2f

static const CLSID WIC_CLASS = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const IID WIC_ID = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
static const GUID RGBA_FORMAT = { 0xf5c7ad2d, 0x6a8d, 0x43dd, { 0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9 } };

static BOOL dark_row(IWICBitmapSource *from, UINT w, UINT y) {
    static unsigned char row[LARGEST_SIDE * 4];
    WICRect at = { 0, (INT)y, (INT)w, 1 };
    if (FAILED(IWICBitmapSource_CopyPixels(from, &at, w * 4, w * 4, row))) return FALSE;
    for (UINT i = 0; i < w * 4; i++) if (i % 4 != 3 && row[i] > DARK_LEVEL) return FALSE;
    return TRUE;
}

static WICRect useful_part(IWICBitmapSource *from, UINT w, UINT h) {
    UINT band = 0;
    if (w * 3 == h * 4) {
        band = h / 8;
        for (UINT i = 1; i < 8 && band; i++) if (!dark_row(from, w, band * i / 8) || !dark_row(from, w, h - 1 - band * i / 8)) band = 0;
        if (band && dark_row(from, w, h / 2)) band = 0;
    }
    UINT tall = h - 2 * band, wide = w;
    if (wide * COVER_H > tall * COVER_W) wide = tall * COVER_W / COVER_H;
    if (tall > wide) tall = wide;
    return (WICRect){ (INT)((w - wide) / 2), (INT)((h - tall) / 2), (INT)wide, (INT)tall };
}

static BOOL scale_to(IWICImagingFactory *wic, IWICBitmapSource *part, WICRect use, UINT widest, UINT h, UINT *w, unsigned char *pixels) {
    IWICBitmapScaler *scaled = NULL;
    IWICFormatConverter *last = NULL;
    *w = (UINT)(use.Width * (INT)h / use.Height) & ~1u;
    if (*w > widest) *w = widest;
    BOOL ok = SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(wic, &scaled))
        && SUCCEEDED(IWICBitmapScaler_Initialize(scaled, part, *w, h, WICBitmapInterpolationModeFant))
        && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(wic, &last))
        && SUCCEEDED(IWICFormatConverter_Initialize(last, (IWICBitmapSource *)scaled, &RGBA_FORMAT, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))
        && SUCCEEDED(IWICFormatConverter_CopyPixels(last, NULL, *w * 4, *w * h * 4, pixels));
    if (last) IWICFormatConverter_Release(last);
    if (scaled) IWICBitmapScaler_Release(scaled);
    return ok;
}

BOOL cover_decode(IStream *stream, Cover *out, LargeCover *large) {
    IWICImagingFactory *wic = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *rgba = NULL;
    IWICBitmap *whole = NULL;
    IWICBitmapClipper *part = NULL;
    UINT w = 0, h = 0;
    BOOL ok = FALSE;
    if (FAILED(CoCreateInstance(&WIC_CLASS, NULL, CLSCTX_INPROC_SERVER, &WIC_ID, (void **)&wic))) return FALSE;
    if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(wic, stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder))
        && SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame))
        && SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, &w, &h)) && w >= 16 && h >= 16 && w <= LARGEST_SIDE && h <= LARGEST_SIDE
        && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(wic, &rgba))
        && SUCCEEDED(IWICFormatConverter_Initialize(rgba, (IWICBitmapSource *)frame, &RGBA_FORMAT, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))
        && SUCCEEDED(IWICImagingFactory_CreateBitmapFromSource(wic, (IWICBitmapSource *)rgba, WICBitmapCacheOnLoad, &whole))) {
        WICRect use = useful_part((IWICBitmapSource *)whole, w, h);
        out->h = COVER_H;
        large->h = LARGE_H;
        ok = use.Width > 0 && use.Height > 0
            && SUCCEEDED(IWICImagingFactory_CreateBitmapClipper(wic, &part))
            && SUCCEEDED(IWICBitmapClipper_Initialize(part, (IWICBitmapSource *)whole, &use))
            && scale_to(wic, (IWICBitmapSource *)part, use, COVER_W, COVER_H, &out->w, out->pixels)
            && scale_to(wic, (IWICBitmapSource *)part, use, LARGE_W, LARGE_H, &large->w, large->pixels);
    }
    if (part) IWICBitmapClipper_Release(part);
    if (whole) IWICBitmap_Release(whole);
    if (rgba) IWICFormatConverter_Release(rgba);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    IWICImagingFactory_Release(wic);
    return ok;
}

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
        BOOL full = highest(c) >= 0.995f;
        for (int k = 0; k < 3; k++) c[k] = full ? c[k] + (1.0f - c[k]) * 0.05f : fminf(c[k] * 1.03f, 1.0f);
    }
}

unsigned int cover_accent(const Cover *from) {
    float sum[HUES][3] = { 0 }, weight[HUES] = { 0 }, all = 0.0f, c[3] = { 0.86f, 0.86f, 0.86f };
    UINT count = from->w * from->h;
    if (!count) return 0;
    for (UINT i = 0; i < count; i++) {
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
