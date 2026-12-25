#ifndef WIDGET_METERS_H
#define WIDGET_METERS_H
#include <stdbool.h>
#include <stddef.h>
#include "../shared/widget.h"

bool read_text(const char *path, char *out, size_t room);
void gpu_read(GpuReading *out);
void battery_read(BatteryReading *out);
void battery_in(const char *root, BatteryReading *out);
float cpu_between(const char *stat, unsigned long long last[2]);
void memory_in(const char *text, float *used_gb, float *total_gb);

#endif
