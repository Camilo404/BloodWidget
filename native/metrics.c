/* System usage for the widget: CPU and RAM from Windows, GPU from the NVIDIA driver (NVML). */
#include <windows.h>

typedef struct {
    float cpu;                        /* percent */
    float ram_used_gb, ram_total_gb;
    float gpu;                        /* percent, or -1 when there is no NVIDIA GPU to read */
    float vram_used_gb, vram_total_gb;
    float gpu_temp;                   /* Celsius, or 0 when unknown */
} MetricsSample;

typedef struct { unsigned int gpu, memory; } NvUtil;
/* Version 2 of the call reports driver-reserved memory apart from `used`, as nvidia-smi does. */
typedef struct { unsigned int version; unsigned long long total, reserved, free, used; } NvMem;
typedef int (*NvInit)(void);
typedef int (*NvHandle)(unsigned int, void **);
typedef int (*NvGetUtil)(void *, NvUtil *);
typedef int (*NvGetMem)(void *, NvMem *);
typedef int (*NvGetTemp)(void *, int, unsigned int *);

static const float GB = 1024.0f * 1024.0f * 1024.0f;

static ULONGLONG ticks(FILETIME t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }

static float cpu_percent(void) {
    static ULONGLONG last_idle, last_total;
    FILETIME idle_t, kernel_t, user_t;
    if (!GetSystemTimes(&idle_t, &kernel_t, &user_t)) return 0.0f;
    ULONGLONG idle = ticks(idle_t), total = ticks(kernel_t) + ticks(user_t); /* kernel includes idle */
    ULONGLONG di = idle - last_idle, dt = total - last_total;
    BOOL first = last_total == 0;
    last_idle = idle;
    last_total = total;
    return first || dt == 0 || di > dt ? 0.0f : 100.0f * (float)(dt - di) / (float)dt;
}

/* Connects to the driver. A driver update or reset breaks the connection, so this may run again. */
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

static void read_gpu(MetricsSample *out) {
    static HMODULE lib;
    static void *device;
    static ULONGLONG next_try;
    static NvGetUtil get_util;
    static NvGetMem get_mem;
    static NvGetTemp get_temp;
    out->gpu = -1.0f;
    if (!device) {
        ULONGLONG now = GetTickCount64();
        if (now < next_try) return;
        next_try = now + 30000;
        if (!lib) lib = LoadLibraryExW(L"nvml.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return;
        get_util = (NvGetUtil)(void *)GetProcAddress(lib, "nvmlDeviceGetUtilizationRates");
        get_mem = (NvGetMem)(void *)GetProcAddress(lib, "nvmlDeviceGetMemoryInfo_v2");
        get_temp = (NvGetTemp)(void *)GetProcAddress(lib, "nvmlDeviceGetTemperature");
        if (!get_util || !get_mem) return;
        device = open_gpu(lib);
        if (!device) return;
    }
    NvUtil util;
    NvMem mem = { .version = sizeof(NvMem) | (2u << 24) };
    if (get_util(device, &util) != 0 || get_mem(device, &mem) != 0) {
        device = NULL; /* connect again, at most every 30 seconds */
        return;
    }
    out->gpu = (float)util.gpu;
    out->vram_used_gb = (float)mem.used / GB;
    out->vram_total_gb = (float)mem.total / GB;
    unsigned int temp;
    if (get_temp && get_temp(device, 0 /* GPU core */, &temp) == 0) out->gpu_temp = (float)temp;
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
}
