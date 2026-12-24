#ifndef WIDGET_TASKBAR_H
#define WIDGET_TASKBAR_H
#include <windows.h>

#define MOST_GAPS 4

typedef struct { LONG from, to; } Span;
typedef struct { RECT at; Span gaps[MOST_GAPS]; int count; } Taskbar;

HWND taskbar_window(void);
BOOL taskbar_read(HMONITOR on, Taskbar *out);

#endif
