#define COBJMACROS
#include "cover.h"
#include <wincodec.h>
#include "../../shared/accent.h"

#define DARK_LEVEL 24
#define LARGEST_SIDE 4096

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

unsigned int cover_accent(const Cover *from) { return accent_of_picture(from); }
