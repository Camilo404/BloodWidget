#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int32_t x, y;
    double hand_x, hand_y;
    double desk_x, desk_y;
    bool inside, down, focused;
    bool on_output;
    bool x11;
    int32_t output_x, output_y;
} BloodLinuxPanel;

typedef bool (*BloodLinuxCursor)(double *x, double *y);
void blood_linux_panel_cursor_source(BloodLinuxCursor source);

bool blood_linux_panel_read(const char *title, BloodLinuxPanel *out);
bool blood_linux_panel_output(const char *title, int32_t x, int32_t y);
bool blood_linux_panel_layer(const char *title, uint32_t layer, uint32_t keyboard);
bool blood_linux_panel_touch(const char *title, const int32_t *part);
void blood_linux_panel_hide_cursor(const char *title, bool hide);
