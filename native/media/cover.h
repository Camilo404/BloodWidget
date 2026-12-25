#ifndef WIDGET_COVER_H
#define WIDGET_COVER_H
#include <windows.h>
#include <objidl.h>

#define COVER_W 228
#define COVER_H 128
#define LARGE_W 912
#define LARGE_H 512

typedef struct { UINT w, h; unsigned char pixels[COVER_W * COVER_H * 4]; } Cover;
typedef struct { UINT w, h; unsigned char pixels[LARGE_W * LARGE_H * 4]; } LargeCover;

BOOL cover_decode(IStream *stream, Cover *out, LargeCover *large);

unsigned int cover_accent(const Cover *from);

#endif
