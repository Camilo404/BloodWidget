#ifndef WIDGET_PICTURE_H
#define WIDGET_PICTURE_H

#define COVER_W 228
#define COVER_H 128
#define LARGE_W 912
#define LARGE_H 512
#define LARGEST_SIDE 4096
#define DARK_LEVEL 24

typedef struct { unsigned int w, h; unsigned char pixels[COVER_W * COVER_H * 4]; } Cover;
typedef struct { unsigned int w, h; unsigned char pixels[LARGE_W * LARGE_H * 4]; } LargeCover;

#endif
