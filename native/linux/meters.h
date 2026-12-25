#ifndef WIDGET_METERS_H
#define WIDGET_METERS_H
#include <stdbool.h>

#define NO_READING -1.0f

typedef struct { float use, used_gb, total_gb, temp; bool missing; } GpuReading;

void gpu_read(GpuReading *out);
float cpu_between(const char *stat, unsigned long long last[2]);
void memory_in(const char *text, float *used_gb, float *total_gb);

#endif
