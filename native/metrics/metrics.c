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

typedef struct { unsigned int version, flags; struct { unsigned int present, percent; } engine[8]; } NvUse;
typedef struct { unsigned int version, total_kb, usable_kb, system_kb, shared_kb, free_kb; } NvMem;
typedef struct { unsigned int version, count; struct { int controller, lowest, highest, now, target; } sensor[3]; } NvHeat;
typedef void *(*NvFind)(unsigned int);
typedef int (*NvInit)(void);
typedef int (*NvList)(void **, unsigned int *);
typedef int (*NvGetBus)(void *, unsigned int *);
typedef int (*NvGetUse)(void *, NvUse *);
typedef int (*NvGetMem)(void *, NvMem *);
typedef int (*NvGetHeat)(void *, unsigned int, NvHeat *);

#define NV_INIT 0x0150e828
#define NV_UNLOAD 0xd22bdd7e
#define NV_LIST 0xe5ac921f
#define NV_BUS 0x1be0b8e5
#define NV_USE 0x60ded2ed
#define NV_MEMORY 0x07f9b368
#define NV_HEAT 0xe3640a56
#define NV_CARDS 64
#define NV_VERSION(type, n) (sizeof(type) | (n) << 16)
#define RETRY_MS 30000

static const float GB = 1024.0f * 1024.0f * 1024.0f;
static const float KB_IN_GB = 1024.0f * 1024.0f;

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

static void *open_gpu(NvFind find) {
    static BOOL started;
    NvInit init = (NvInit)find(NV_INIT), stop = (NvInit)find(NV_UNLOAD);
    NvList list = (NvList)find(NV_LIST);
    NvGetBus get_bus = (NvGetBus)find(NV_BUS);
    void *cards[NV_CARDS], *first = NULL;
    unsigned int count = 0, lowest = 0;
    if (!init || !list) return NULL;
    if (started && stop) stop();
    started = init() == 0;
    if (!started || list(cards, &count) != 0) return NULL;
    for (unsigned int i = 0; i < count && i < NV_CARDS; i++) {
        unsigned int bus = MAXUINT;
        if (get_bus && get_bus(cards[i], &bus) != 0) bus = MAXUINT;
        if (first && bus >= lowest) continue;
        first = cards[i];
        lowest = bus;
    }
    return first;
}

static BOOL read_nvidia(MetricsSample *out) {
    static HMODULE lib;
    static void *device;
    static ULONGLONG next_try;
    static NvGetUse get_use;
    static NvGetMem get_mem;
    static NvGetHeat get_heat;
    if (!device) {
        ULONGLONG now = GetTickCount64();
        if (now < next_try) return FALSE;
        next_try = now + RETRY_MS;
        if (!lib) lib = LoadLibraryExW(L"nvapi64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return FALSE;
        NvFind find = (NvFind)(void *)GetProcAddress(lib, "nvapi_QueryInterface");
        if (!find) return FALSE;
        get_use = (NvGetUse)find(NV_USE);
        get_mem = (NvGetMem)find(NV_MEMORY);
        get_heat = (NvGetHeat)find(NV_HEAT);
        if (!get_use || !get_mem) return FALSE;
        device = open_gpu(find);
        if (!device) return FALSE;
    }
    NvUse use = { .version = NV_VERSION(NvUse, 1) };
    NvMem mem = { .version = NV_VERSION(NvMem, 2) };
    NvHeat heat = { .version = NV_VERSION(NvHeat, 2) };
    if (get_use(device, &use) != 0 || !(use.engine[0].present & 1) || get_mem(device, &mem) != 0) {
        device = NULL;
        return FALSE;
    }
    out->gpu = (float)use.engine[0].percent;
    out->vram_used_gb = mem.usable_kb > mem.free_kb ? (float)(mem.usable_kb - mem.free_kb) / KB_IN_GB : 0.0f;
    out->vram_total_gb = (float)mem.total_kb / KB_IN_GB;
    if (get_heat && get_heat(device, 0, &heat) == 0 && heat.count > 0) out->gpu_temp = (float)heat.sensor[0].now;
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
