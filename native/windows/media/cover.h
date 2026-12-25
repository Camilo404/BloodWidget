#ifndef WIDGET_COVER_H
#define WIDGET_COVER_H
#include <windows.h>
#include <objidl.h>
#include "../../shared/picture.h"

BOOL cover_decode(IStream *stream, Cover *out, LargeCover *large);

unsigned int cover_accent(const Cover *from);

#endif
