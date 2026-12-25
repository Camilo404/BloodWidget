#include "idle.h"
#include "meters.h"
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#define GB (1024.0f * 1024.0f * 1024.0f)
#define LOOK_MS 30000.0
#define FEW_READINGS 15
#define MANY_READINGS 900
#define REST_MS 20000.0
#define NVIDIA 0x10de
#define SMALL_CARD_GB 2.0f
#define PATH_ROOM 512

typedef struct { unsigned int gpu, memory; } NvUse;
typedef struct { unsigned long long total, free, used; } NvMemory;

static struct {
    int (*init)(void);
    int (*stop)(void);
    int (*find)(const char *, void **);
    int (*use)(void *, NvUse *);
    int (*memory)(void *, NvMemory *);
    int (*heat)(void *, int, unsigned int *);
} nv;

typedef struct { char folder[PATH_ROOM], bus[32]; float total; bool shares, found; } Card;

static Card nvidia, other;

static bool read_number(const char *folder, const char *name, double *out) {
    char path[PATH_ROOM + 280];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *f = fopen(path, "re");
    if (!f) return false;
    char text[64] = "";
    bool ok = fgets(text, sizeof text, f) != NULL;
    fclose(f);
    unsigned int hex;
    if (ok && !strncmp(text, "0x", 2)) return sscanf(text, "%x", &hex) == 1 && (*out = hex, true);
    return ok && sscanf(text, "%lf", out) == 1;
}

static bool says(const char *folder, const char *name, const char *want) {
    char path[PATH_ROOM + 280], text[32] = "";
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *f = fopen(path, "re");
    if (!f) return false;
    bool ok = fgets(text, sizeof text, f) && !strncmp(text, want, strlen(want));
    fclose(f);
    return ok;
}

static bool load_nvidia(void) {
    static bool tried;
    if (!tried) {
        tried = true;
        void *lib = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
        if (lib) {
            *(void **)&nv.init = dlsym(lib, "nvmlInit_v2");
            *(void **)&nv.stop = dlsym(lib, "nvmlShutdown");
            *(void **)&nv.find = dlsym(lib, "nvmlDeviceGetHandleByPciBusId_v2");
            *(void **)&nv.use = dlsym(lib, "nvmlDeviceGetUtilizationRates");
            *(void **)&nv.memory = dlsym(lib, "nvmlDeviceGetMemoryInfo");
            *(void **)&nv.heat = dlsym(lib, "nvmlDeviceGetTemperature");
        }
    }
    return nv.init && nv.stop && nv.find && nv.use && nv.memory;
}

static void look_for_cards(void) {
    static double looked = -1e9;
    if (now_ms() - looked < LOOK_MS) return;
    looked = now_ms();
    memset(&nvidia, 0, sizeof nvidia);
    memset(&other, 0, sizeof other);
    DIR *all = opendir("/sys/class/drm");
    if (!all) return;
    for (struct dirent *one; (one = readdir(all));) {
        int number, end = 0;
        double vendor, total = 0.0, lent = 0.0, use;
        if (sscanf(one->d_name, "card%d%n", &number, &end) != 1 || one->d_name[end]) continue;
        Card card = { 0 };
        snprintf(card.folder, sizeof card.folder, "/sys/class/drm/card%d/device", number);
        if (!read_number(card.folder, "vendor", &vendor)) continue;
        card.found = true;
        if ((int)vendor == NVIDIA && load_nvidia()) {
            char path[PATH_ROOM + 16], line[128];
            snprintf(path, sizeof path, "%s/uevent", card.folder);
            FILE *f = fopen(path, "re");
            while (f && fgets(line, sizeof line, f)) if (sscanf(line, "PCI_SLOT_NAME=%31s", card.bus) == 1) break;
            if (f) fclose(f);
            if (card.bus[0]) nvidia = card;
        } else if (read_number(card.folder, "gpu_busy_percent", &use)) {
            read_number(card.folder, "mem_info_vram_total", &total);
            card.shares = total < SMALL_CARD_GB * GB && read_number(card.folder, "mem_info_gtt_total", &lent);
            card.total = (float)(total + lent) / GB;
            if (!other.found || card.total > other.total) other = card;
        }
    }
    closedir(all);
}

/* A laptop turns its second card off when nobody uses it. Asking for readings keeps it on, so after a while without use this lets go, and seldom again if the card stays on for somebody else. */
static bool read_nvidia(GpuReading *out) {
    static bool open;
    static int quiet, patience = FEW_READINGS;
    static double rested = -1e9;
    static void *device;
    static GpuReading last;
    bool sleeps = nvidia.found && says(nvidia.folder, "power/control", "auto");
    bool asleep = sleeps && !says(nvidia.folder, "power/runtime_status", "active");
    if (asleep) patience = FEW_READINGS;
    bool resting = sleeps && now_ms() - rested < REST_MS;
    if (!nvidia.found || asleep || resting) {
        if (open) nv.stop();
        open = false;
        quiet = 0;
        *out = last;
        return nvidia.found && !asleep;
    }
    if (!open) open = nv.init() == 0 && (nv.find(nvidia.bus, &device) == 0 || (nv.stop(), false));
    NvUse use;
    NvMemory memory;
    unsigned int heat = 0;
    if (!open) return false;
    if (nv.use(device, &use) || nv.memory(device, &memory)) {
        nv.stop();
        open = false;
        return false;
    }
    if (nv.heat && nv.heat(device, 0, &heat)) heat = 0;
    last = *out = (GpuReading){ (float)use.gpu, (float)memory.used / GB, (float)memory.total / GB, (float)heat, false };
    quiet = use.gpu ? 0 : quiet + 1;
    if (sleeps && other.found && quiet >= patience) {
        quiet = 0;
        patience = MANY_READINGS;
        rested = now_ms();
    }
    return true;
}

static float heat_of(const Card *card) {
    char folder[PATH_ROOM + 8];
    double heat = 0.0;
    snprintf(folder, sizeof folder, "%s/hwmon", card->folder);
    DIR *all = opendir(folder);
    if (!all) return 0.0f;
    for (struct dirent *one; (one = readdir(all));) {
        char name[280];
        if (one->d_name[0] == '.') continue;
        snprintf(name, sizeof name, "%s/temp1_input", one->d_name);
        if (read_number(folder, name, &heat)) break;
    }
    closedir(all);
    return (float)heat / 1000.0f;
}

void gpu_read(GpuReading *out) {
    double use, used = 0.0, lent = 0.0;
    look_for_cards();
    if (read_nvidia(out)) return;
    *out = (GpuReading){ .use = NO_READING, .missing = !nvidia.found && !other.found };
    if (!other.found || !read_number(other.folder, "gpu_busy_percent", &use)) return;
    read_number(other.folder, "mem_info_vram_used", &used);
    if (other.shares) read_number(other.folder, "mem_info_gtt_used", &lent);
    *out = (GpuReading){ (float)use, (float)(used + lent) / GB, other.total, heat_of(&other), false };
}
