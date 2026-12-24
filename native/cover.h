#ifndef WIDGET_COVER_H
#define WIDGET_COVER_H
#include <windows.h>
#include <objidl.h>

#define COVER_W 228
#define COVER_H 128

typedef struct { UINT w, h; unsigned char pixels[COVER_W * COVER_H * 4]; } Cover;

BOOL cover_decode(IStream *stream, Cover *out);

unsigned int cover_accent(const Cover *from);

#endif
