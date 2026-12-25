#ifndef WIDGET_LINUX_COVER_H
#define WIDGET_LINUX_COVER_H
#include <stdbool.h>
#include <stddef.h>
#include "../shared/picture.h"

typedef struct { unsigned int number, w, h, accent; } CoverNote;

void cover_want(const char *address, const char *title);
CoverNote cover_note(void);
bool cover_decode(const unsigned char *bytes, size_t size, Cover *out, LargeCover *large);

#endif
