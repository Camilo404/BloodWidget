#include <windows.h>
#include "gpu.h"
#include "network.h"

typedef struct {
    float cpu;
    float ram_used_gb, ram_total_gb;
    float gpu;
    float vram_used_gb, vram_total_gb;
    float gpu_temp;
    int no_gpu;
    float net_down, net_up;
} MetricsSample;

typedef struct { unsigned int gpu, memory; } NvUtil;
typedef struct { unsigned int version; unsigned long long total, reserved, free, used; } NvMem;
typedef int (*NvInit)(void);
typedef int (*NvHandle)(unsigned int, void **);
typedef int (*NvGetUtil)(void *, NvUtil *);
typedef int (*NvGetMem)(void *, NvMem *);
typedef int (*NvGetTemp)(void *, int, unsigned int *);

#define NVML_GPU_CORE 0
#define RETRY_MS 30000

static const float GB = 1024.0f * 1024.0f * 1024.0f;

static ULONGLONG ticks(FILETIME t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }

static float cpu_percent(void) {
    static ULONGLONG last_idle, last_total;
    FILETIME idle_t, kernel_t, user_t;
    if (!GetSystemTimes(&idle_t, &kernel_t, &user_t)) return NO_READING;
    ULONGLONG idle = ticks(idle_t), total = ticks(kernel_t) + ticks(user_t);
    ULONGLONG di = idle - last_idle, dt = total - last_total;
    BOOL first = last_total == 0;
    last_idle = idle;
    last_total = total;
    return first || dt == 0 || di > dt ? NO_READING : 100.0f * (float)(dt - di) / (float)dt;
}

static void *open_gpu(HMODULE lib) {
    static BOOL started;
    NvInit init = (NvInit)(void *)GetProcAddress(lib, "nvmlInit_v2");
    NvInit stop = (NvInit)(void *)GetProcAddress(lib, "nvmlShutdown");
    NvHandle handle = (NvHandle)(void *)GetProcAddress(lib, "nvmlDeviceGetHandleByIndex_v2");
    void *device = NULL;
    if (!init || !handle) return NULL;
    if (started && stop) stop();
    started = init() == 0;
    return started && handle(0, &device) == 0 ? device : NULL;
}

static BOOL read_nvidia(MetricsSample *out) {
    static HMODULE lib;
    static void *device;
    static ULONGLONG next_try;
    static NvGetUtil get_util;
    static NvGetMem get_mem;
    static NvGetTemp get_temp;
    if (!device) {
        ULONGLONG now = GetTickCount64();
        if (now < next_try) return FALSE;
        next_try = now + RETRY_MS;
        if (!lib) lib = LoadLibraryExW(L"nvml.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return FALSE;
        get_util = (NvGetUtil)(void *)GetProcAddress(lib, "nvmlDeviceGetUtilizationRates");
        get_mem = (NvGetMem)(void *)GetProcAddress(lib, "nvmlDeviceGetMemoryInfo_v2");
        get_temp = (NvGetTemp)(void *)GetProcAddress(lib, "nvmlDeviceGetTemperature");
        if (!get_util || !get_mem) return FALSE;
        device = open_gpu(lib);
        if (!device) return FALSE;
    }
    NvUtil util;
    NvMem mem = { .version = sizeof(NvMem) | (2u << 24) };
    if (get_util(device, &util) != 0 || get_mem(device, &mem) != 0) {
        device = NULL;
        return FALSE;
    }
    out->gpu = (float)util.gpu;
    out->vram_used_gb = (float)mem.used / GB;
    out->vram_total_gb = (float)mem.total / GB;
    unsigned int temp;
    if (get_temp && get_temp(device, NVML_GPU_CORE, &temp) == 0) out->gpu_temp = (float)temp;
    return TRUE;
}

static void read_gpu(MetricsSample *out) {
    GpuReading other;
    if (read_nvidia(out)) return;
    gpu_counters_read(&other);
    out->gpu = other.use;
    out->vram_used_gb = other.used_gb;
    out->vram_total_gb = other.total_gb;
    out->gpu_temp = other.temp;
    out->no_gpu = other.missing;
}

void metrics_read(MetricsSample *out) {
    ZeroMemory(out, sizeof *out);
    out->cpu = cpu_percent();
    MEMORYSTATUSEX mem = { .dwLength = sizeof mem };
    if (GlobalMemoryStatusEx(&mem)) {
        out->ram_total_gb = (float)mem.ullTotalPhys / GB;
        out->ram_used_gb = (float)(mem.ullTotalPhys - mem.ullAvailPhys) / GB;
    }
    read_gpu(out);
    if (!network_read(&out->net_down, &out->net_up)) out->net_down = out->net_up = NO_READING;
}
