/* Decodes the picture of what is playing, cuts it to its useful part, and picks a color from it. */
#define COBJMACROS
#include "cover.h"
#include <wincodec.h>
#include <math.h>

static const CLSID WIC_CLASS = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const IID WIC_ID = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
static const GUID RGBA_FORMAT = { 0xf5c7ad2d, 0x6a8d, 0x43dd, { 0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9 } };

/* Whether a row of the picture is black from side to side, or nearly. */
static BOOL dark_row(IWICBitmapSource *from, UINT w, UINT y) {
    static unsigned char row[4096 * 4];
    WICRect at = { 0, (INT)y, (INT)w, 1 };
    if (FAILED(IWICBitmapSource_CopyPixels(from, &at, w * 4, w * 4, row))) return FALSE;
    for (UINT i = 0; i < w * 4; i++) if (i % 4 != 3 && row[i] > 24) return FALSE;
    return TRUE;
}

/* The part worth showing: without the black bands video sites add, and neither tall nor wider than a video. */
static WICRect useful_part(IWICBitmapSource *from, UINT w, UINT h) {
    UINT band = 0;
    if (w * 3 == h * 4) { /* 4:3 with a 16:9 picture inside */
        band = h / 8;
        for (UINT i = 1; i < 8 && band; i++) if (!dark_row(from, w, band * i / 8) || !dark_row(from, w, h - 1 - band * i / 8)) band = 0;
        if (band && dark_row(from, w, h / 2)) band = 0; /* the picture itself is dark */
    }
    UINT tall = h - 2 * band, wide = w;
    if (wide * COVER_H > tall * COVER_W) wide = tall * COVER_W / COVER_H;
    if (tall > wide) tall = wide;
    return (WICRect){ (INT)((w - wide) / 2), (INT)((h - tall) / 2), (INT)wide, (INT)tall };
}

BOOL cover_decode(IStream *stream, Cover *out) {
    IWICImagingFactory *wic = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *rgba = NULL, *last = NULL;
    IWICBitmap *whole = NULL;
    IWICBitmapClipper *part = NULL;
    IWICBitmapScaler *scaled = NULL;
    UINT w = 0, h = 0;
    BOOL ok = FALSE;
    if (FAILED(CoCreateInstance(&WIC_CLASS, NULL, CLSCTX_INPROC_SERVER, &WIC_ID, (void **)&wic))) return FALSE;
    if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(wic, stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder))
        && SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame))
        && SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, &w, &h)) && w >= 16 && h >= 16 && w <= 4096 && h <= 4096
        && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(wic, &rgba))
        && SUCCEEDED(IWICFormatConverter_Initialize(rgba, (IWICBitmapSource *)frame, &RGBA_FORMAT, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))
        && SUCCEEDED(IWICImagingFactory_CreateBitmapFromSource(wic, (IWICBitmapSource *)rgba, WICBitmapCacheOnLoad, &whole))) {
        WICRect use = useful_part((IWICBitmapSource *)whole, w, h);
        out->h = COVER_H;
        out->w = (UINT)(use.Width * COVER_H / use.Height) & ~1u;
        if (out->w > COVER_W) out->w = COVER_W;
        ok = use.Width > 0 && use.Height > 0
            && SUCCEEDED(IWICImagingFactory_CreateBitmapClipper(wic, &part))
            && SUCCEEDED(IWICBitmapClipper_Initialize(part, (IWICBitmapSource *)whole, &use))
            && SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(wic, &scaled))
            && SUCCEEDED(IWICBitmapScaler_Initialize(scaled, (IWICBitmapSource *)part, out->w, out->h, WICBitmapInterpolationModeFant))
            /* The scaler may swap red and blue, so the order is settled after it. */
            && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(wic, &last))
            && SUCCEEDED(IWICFormatConverter_Initialize(last, (IWICBitmapSource *)scaled, &RGBA_FORMAT, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))
            && SUCCEEDED(IWICFormatConverter_CopyPixels(last, NULL, out->w * 4, out->w * out->h * 4, out->pixels));
    }
    if (last) IWICFormatConverter_Release(last);
    if (scaled) IWICBitmapScaler_Release(scaled);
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

/* The color that stands out most in the picture, not the most common one: that is often a dull
   background. A picture in black and white gives a light gray. */
unsigned int cover_accent(const Cover *from) {
    float sum[24][3] = { 0 }, weight[24] = { 0 }, all = 0.0f, c[3] = { 0.86f, 0.86f, 0.86f };
    UINT count = from->w * from->h;
    if (!count) return 0;
    for (UINT i = 0; i < count; i++) {
        float p[3] = { from->pixels[i * 4] / 255.0f, from->pixels[i * 4 + 1] / 255.0f, from->pixels[i * 4 + 2] / 255.0f };
        float most = fmaxf(p[0], fmaxf(p[1], p[2])), least = fminf(p[0], fminf(p[1], p[2])), chroma = most - least;
        if (chroma < 0.12f) continue;
        float hue = most == p[0] ? (p[1] - p[2]) / chroma : most == p[1] ? 2.0f + (p[2] - p[0]) / chroma : 4.0f + (p[0] - p[1]) / chroma;
        int bin = (int)((hue < 0.0f ? hue + 6.0f : hue) * 4.0f) % 24;
        float w = chroma * most;
        for (int k = 0; k < 3; k++) sum[bin][k] += p[k] * w;
        weight[bin] += w;
        all += w;
    }
    if (all > 0.004f * (float)count) {
        int best = 0;
        float score = 0.0f;
        for (int b = 0; b < 24; b++) {
            float around = weight[b] + 0.5f * (weight[(b + 1) % 24] + weight[(b + 23) % 24]);
            if (around > score && weight[b] > 0.0f) score = around, best = b;
        }
        for (int k = 0; k < 3; k++) c[k] = sum[best][k] / weight[best];
        /* As strong as ink: full of color first, then only as light as reading it takes. */
        float most = fmaxf(c[0], fmaxf(c[1], c[2])), least = fminf(c[0], fminf(c[1], c[2]));
        float wanted = fmaxf((most - least) / most, 0.6f), scale = wanted / ((most - least) / most);
        for (int k = 0; k < 3; k++) c[k] = fminf(fmaxf(1.0f - (1.0f - c[k] / most) * scale, 0.0f), 1.0f) * fmaxf(most, 0.78f);
        for (int i = 0; i < 60 && brightness(c) < 0.2f; i++) {
            BOOL full = fmaxf(c[0], fmaxf(c[1], c[2])) >= 0.995f;
            for (int k = 0; k < 3; k++) c[k] = full ? c[k] + (1.0f - c[k]) * 0.05f : fminf(c[k] * 1.03f, 1.0f);
        }
    }
    return (unsigned int)(c[0] * 255.0f + 0.5f) << 16 | (unsigned int)(c[1] * 255.0f + 0.5f) << 8 | (unsigned int)(c[2] * 255.0f + 0.5f);
}
