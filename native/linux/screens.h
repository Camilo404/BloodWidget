#ifndef WIDGET_SCREENS_H
#define WIDGET_SCREENS_H
#include "hypr.h"

int wayland_monitors(Monitor *out);
int x11_monitors(Monitor *out);
bool x11_full_screen(void);

#endif
