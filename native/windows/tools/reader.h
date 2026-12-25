#ifndef WIDGET_READER_H
#define WIDGET_READER_H
#include <windows.h>

#define NO_READER -1

typedef struct { const DWORD *px; int stride, w, h; } Pixels;

int read_text(Pixels from, wchar_t *out, int room);

#endif
