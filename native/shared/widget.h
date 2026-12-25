#ifndef WIDGET_WIDGET_H
#define WIDGET_WIDGET_H

#define NO_READING -1.0f
#define MOST_GAPS 4

static const float GB = 1024.0f * 1024.0f * 1024.0f;

enum { LEVEL_DESKTOP, LEVEL_TOP, LEVEL_TASKBAR };
enum { TRACK_NONE, TRACK_PAUSED, TRACK_PLAYING };
enum { POWER_BATTERY, POWER_CHARGING, POWER_PLUGGED };
enum { PICK_COLOR = 1, PICK_TEXT };
enum { PICK_IDLE, PICK_CHOOSING, PICK_READING };
enum { PICK_DONE, PICK_CANCELLED, PICK_FAILED, PICK_NO_READER };
enum { ORDER_PLAY_PAUSE = 1, ORDER_NEXT, ORDER_PREVIOUS, ORDER_SEEK };

typedef struct {
    float cpu, ram_used_gb, ram_total_gb, gpu, vram_used_gb, vram_total_gb, gpu_temp;
    int no_gpu;
    float net_down, net_up;
    float battery, battery_minutes;
    int no_battery, power;
} MetricsSample;

typedef struct { float level, minutes; int missing, power; } BatteryReading;

typedef struct { float use, used_gb, total_gb, temp; int missing; } GpuReading;

typedef struct {
    float cpu, ram_gb;
    unsigned int cpu_len, ram_len;
    unsigned char cpu_name[48], ram_name[48];
} BusyProcesses;

typedef struct {
    int state;
    float progress;
    unsigned int cover, cover_w, cover_h, accent, title_len, artist_len;
    unsigned char title[160], artist[96];
    float seconds;
    unsigned int can_seek;
} MediaTrack;

typedef struct { float x, y; int inside, down; float desk_x, desk_y; } WidgetPointer;

typedef struct {
    float left, top, right, bottom;
    int free_left, free_top, free_right, free_bottom;
    float bar_top, bar_bottom, gaps[2 * MOST_GAPS];
} WidgetScreen;

typedef struct { float idle_ms, scale, x, y, w, h, hand_x, hand_y; int busy, leave; } WidgetRest;

typedef struct { int serial, state, kind, result, value; } WidgetPick;

typedef struct { int major, minor, patch; } ReleaseNumber;

#endif
