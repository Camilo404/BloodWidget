#ifndef WIDGET_HYPR_H
#define WIDGET_HYPR_H
#include <stdbool.h>
#include <stddef.h>

typedef struct { int left, top, right, bottom; } Box;
typedef struct { Box whole, free; float scale; int workspace; } Monitor;

#define MOST_MONITORS 8

int hypr_monitors(Monitor *out);
bool hypr_cursor(double *x, double *y);
bool hypr_full_screen(int workspace);
bool hypr_animates(void);

int monitors_in(const char *text, Monitor *out);
bool full_screen_in(const char *workspaces, const char *clients, int workspace);

#endif
