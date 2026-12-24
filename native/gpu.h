#ifndef WIDGET_GPU_H
#define WIDGET_GPU_H

#define NO_READING -1.0f

typedef struct {
    float use;
    float used_gb, total_gb;
    float temp;
    int missing;
} GpuReading;

void gpu_counters_read(GpuReading *out);

#endif
