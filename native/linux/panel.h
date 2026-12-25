// What a program's own C code may read and change in the layer-shell panels it opened, by title.
// Call these from the thread that runs the window. They return false without such a panel.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int32_t x, y;               // its origin, across all outputs
    double hand_x, hand_y;      // the pointer, from that origin
    bool inside, down, focused;
    bool on_output;             // false after its output is gone
    bool x11;                   // a window of X11, where there is no layer shell
    int32_t output_x, output_y; // the corner of its output
} BloodLinuxPanel;

// Where the pointer is across all outputs, for compositors that can tell. Used while dragging.
typedef bool (*BloodLinuxCursor)(double *x, double *y);
void blood_linux_panel_cursor_source(BloodLinuxCursor source);

bool blood_linux_panel_read(const char *title, BloodLinuxPanel *out);
// Moves it to the output with that corner; it keeps its origin.
bool blood_linux_panel_output(const char *title, int32_t x, int32_t y);
// Values of zwlr_layer_shell_v1: layer 0 background to 3 overlay; keyboard 0 none, 1 exclusive, 2 on demand.
bool blood_linux_panel_layer(const char *title, uint32_t layer, uint32_t keyboard);
// The part that takes the pointer: x, y, w and h, or all of it with NULL.
bool blood_linux_panel_touch(const char *title, const int32_t *part);
void blood_linux_panel_hide_cursor(const char *title, bool hide);
