/* The picture of what is playing, as the widget shows it. */
#ifndef WIDGET_COVER_H
#define WIDGET_COVER_H
#include <windows.h>
#include <objidl.h>

/* The largest picture kept: twice the points it is drawn at. Wide enough for a video. */
#define COVER_W 228
#define COVER_H 128

typedef struct { UINT w, h; unsigned char pixels[COVER_W * COVER_H * 4]; /* RGBA, rows without gaps */ } Cover;

/* Reads a picture, cut and scaled to fit. FALSE when it is not one. */
BOOL cover_decode(IStream *stream, Cover *out);

/* A color from it, 0xRRGGBB, readable on black. 0 when it is empty. */
unsigned int cover_accent(const Cover *from);

#endif
