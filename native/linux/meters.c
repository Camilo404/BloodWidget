#include "meters.h"
#include "idle.h"
#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GB (1024.0f * 1024.0f * 1024.0f)
#define KB_IN_GB (1024.0f * 1024.0f)
#define CARDS 32
#define EVERY_MS 900.0
#define STALE_MS 3000.0
#define FIRST_US 400000
#define NAME_ROOM 14

typedef struct {
    float cpu, ram_used_gb, ram_total_gb, gpu, vram_used_gb, vram_total_gb, gpu_temp;
    int no_gpu;
    float net_down, net_up;
} MetricsSample;

typedef struct { float cpu, ram_gb; unsigned int cpu_len, ram_len; unsigned char cpu_name[48], ram_name[48]; } BusyProcesses;

static bool read_text(const char *path, char *out, size_t room) {
    FILE *f = fopen(path, "re");
    if (!f) return false;
    size_t got = fread(out, 1, room - 1, f);
    fclose(f);
    out[got] = 0;
    return got > 0;
}

float cpu_between(const char *stat, unsigned long long last[2]) {
    unsigned long long t[8] = { 0 }, all = 0;
    if (sscanf(stat, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6], &t[7]) < 4) return NO_READING;
    for (int i = 0; i < 8; i++) all += t[i];
    unsigned long long idle = t[3] + t[4], di = idle - last[0], dt = all - last[1];
    bool first = !last[1], back = idle < last[0] || all <= last[1];
    last[0] = idle;
    last[1] = all;
    return first || back || di > dt ? NO_READING : 100.0f * (float)(dt - di) / (float)dt;
}

void memory_in(const char *text, float *used_gb, float *total_gb) {
    unsigned long long total = 0, ready = 0;
    const char *t = strstr(text, "MemTotal:"), *a = strstr(text, "MemAvailable:");
    if (!t || !a || sscanf(t, "MemTotal: %llu", &total) != 1 || sscanf(a, "MemAvailable: %llu", &ready) != 1 || ready > total) return;
    *total_gb = (float)total / KB_IN_GB;
    *used_gb = (float)(total - ready) / KB_IN_GB;
}

typedef struct { char name[32]; unsigned long long in, out; } NetCard;

static int list_cards(NetCard *out) {
    int n = 0;
    char line[512], path[96];
    FILE *f = fopen("/proc/net/dev", "re");
    while (f && n < CARDS && fgets(line, sizeof line, f)) {
        NetCard c;
        if (sscanf(line, " %31[^:]: %llu %*u %*u %*u %*u %*u %*u %*u %llu", c.name, &c.in, &c.out) != 3) continue;
        snprintf(path, sizeof path, "/sys/class/net/%s/device", c.name);
        if (!access(path, F_OK)) out[n++] = c;
    }
    if (f) fclose(f);
    return n;
}

static void read_network(MetricsSample *out) {
    static NetCard last[CARDS];
    static int last_count;
    static double last_at;
    NetCard now[CARDS];
    int count = list_cards(now);
    double at = now_ms(), seconds = (at - last_at) / 1000.0, in = 0.0, sent = 0.0;
    bool known = false;
    for (int i = 0; i < count; i++) {
        for (int k = 0; k < last_count; k++) {
            if (strcmp(now[i].name, last[k].name) || now[i].in < last[k].in || now[i].out < last[k].out) continue;
            in += (double)(now[i].in - last[k].in);
            sent += (double)(now[i].out - last[k].out);
            known = true;
        }
    }
    memcpy(last, now, (size_t)count * sizeof *now);
    last_count = count;
    last_at = at;
    known = known && seconds > 0.0;
    out->net_down = known ? (float)(in / seconds) : NO_READING;
    out->net_up = known ? (float)(sent / seconds) : NO_READING;
}

void metrics_read(MetricsSample *out) {
    static unsigned long long last[2];
    char text[4096];
    GpuReading gpu;
    memset(out, 0, sizeof *out);
    out->cpu = read_text("/proc/stat", text, sizeof text) ? cpu_between(text, last) : NO_READING;
    if (read_text("/proc/meminfo", text, sizeof text)) memory_in(text, &out->ram_used_gb, &out->ram_total_gb);
    gpu_read(&gpu);
    out->gpu = gpu.use;
    out->vram_used_gb = gpu.used_gb;
    out->vram_total_gb = gpu.total_gb;
    out->gpu_temp = gpu.temp;
    out->no_gpu = gpu.missing;
    read_network(out);
}

typedef struct { int id; unsigned long long born, used; } Spent;
typedef struct { char name[20]; unsigned long long used, memory; } Program;
typedef struct { Spent *items; size_t count; double at; } Sampled;

static pthread_mutex_t busy_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t busy_wake = PTHREAD_COND_INITIALIZER;
static BusyProcesses latest = { .cpu = -1.0f, .ram_gb = -1.0f };
static double latest_at = -1e9;
static bool asked;

static bool read_process(const char *id, Spent *spent, Program *program) {
    char path[300], text[1024];
    unsigned long long user, kernel, all, shared;
    unsigned int flags;
    snprintf(path, sizeof path, "/proc/%s/stat", id);
    if (!read_text(path, text, sizeof text)) return false;
    char *from = strchr(text, '('), *to = strrchr(text, ')');
    if (!from || !to || to <= from) return false;
    if (sscanf(to + 1, " %*c %*d %*d %*d %*d %*d %u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %llu", &flags, &user, &kernel, &spent->born) != 4) return false;
    if (flags & 0x00200000) return false;
    snprintf(program->name, sizeof program->name, "%.*s", (int)(to - from - 1), from + 1);
    spent->id = atoi(id);
    spent->used = user + kernel;
    snprintf(path, sizeof path, "/proc/%s/statm", id);
    if (!read_text(path, text, sizeof text) || sscanf(text, "%*u %llu %llu", &all, &shared) != 2) return false;
    program->memory = all > shared ? all - shared : 0;
    return true;
}

static unsigned long long spent_since(const Sampled *last, const Spent *now) {
    for (size_t i = 0; i < last->count; i++)
        if (last->items[i].id == now->id && last->items[i].born == now->born) return now->used > last->items[i].used ? now->used - last->items[i].used : 0;
    return now->used;
}

static unsigned int write_name(const char *name, unsigned char *out) {
    size_t len = 0, letters = 0, cut = 0;
    for (; name[len]; len++) {
        if (((unsigned char)name[len] & 0xc0) == 0x80) continue;
        if (++letters == NAME_ROOM) cut = len;
    }
    if (letters <= NAME_ROOM) cut = len;
    memcpy(out, name, cut);
    if (letters > NAME_ROOM) {
        memcpy(out + cut, "\xe2\x80\xa6", 3);
        cut += 3;
    }
    return (unsigned int)cut;
}

static bool sample(Sampled *last, BusyProcesses *out) {
    size_t room = 512, seen = 0, count = 0;
    DIR *all = opendir("/proc");
    Spent *now = malloc(room * sizeof *now);
    Program *programs = malloc(room * sizeof *programs);
    double at = now_ms();
    for (struct dirent *one; all && now && programs && (one = readdir(all));) {
        Program p = { 0 };
        if (!isdigit((unsigned char)one->d_name[0])) continue;
        if (seen == room) {
            Spent *a = realloc(now, 2 * room * sizeof *now);
            if (a) now = a;
            Program *b = realloc(programs, 2 * room * sizeof *programs);
            if (b) programs = b;
            if (!a || !b) break;
            room *= 2;
        }
        if (!read_process(one->d_name, &now[seen], &p)) continue;
        p.used = last->items ? spent_since(last, &now[seen]) : 0;
        seen++;
        size_t k = 0;
        while (k < count && strcmp(programs[k].name, p.name)) k++;
        if (k == count) programs[count++] = p;
        else {
            programs[k].used += p.used;
            programs[k].memory += p.memory;
        }
    }
    if (all) closedir(all);
    if (!now || !programs || !count) {
        free(now);
        free(programs);
        return false;
    }
    const Program *cpu = programs, *ram = programs;
    for (size_t i = 1; i < count; i++) {
        if (programs[i].used > cpu->used) cpu = &programs[i];
        if (programs[i].memory > ram->memory) ram = &programs[i];
    }
    memset(out, 0, sizeof *out);
    out->cpu = -1.0f;
    out->ram_gb = (float)((double)ram->memory * (double)sysconf(_SC_PAGESIZE)) / GB;
    out->ram_len = write_name(ram->name, out->ram_name);
    if (last->items && at > last->at) {
        double whole = (at - last->at) / 1000.0 * (double)sysconf(_SC_CLK_TCK) * (double)sysconf(_SC_NPROCESSORS_ONLN);
        double use = 100.0 * (double)cpu->used / whole;
        out->cpu = (float)(use > 100.0 ? 100.0 : use);
        out->cpu_len = write_name(cpu->name, out->cpu_name);
    }
    free(programs);
    free(last->items);
    *last = (Sampled){ now, seen, at };
    return true;
}

static void *follow_processes(void *unused) {
    (void)unused;
    Sampled last = { 0 };
    for (;;) {
        pthread_mutex_lock(&busy_lock);
        while (!asked) pthread_cond_wait(&busy_wake, &busy_lock);
        asked = false;
        pthread_mutex_unlock(&busy_lock);
        BusyProcesses now;
        double since = now_ms() - last.at;
        if (last.items && since < EVERY_MS) continue;
        if (!last.items || since > STALE_MS) {
            if (!sample(&last, &now)) continue;
            usleep(FIRST_US);
        }
        if (!sample(&last, &now)) continue;
        pthread_mutex_lock(&busy_lock);
        latest = now;
        latest_at = now_ms();
        pthread_mutex_unlock(&busy_lock);
    }
    return NULL;
}

void widget_busiest(BusyProcesses *out) {
    static bool started;
    pthread_mutex_lock(&busy_lock);
    if (!started) {
        pthread_t thread;
        started = !pthread_create(&thread, NULL, follow_processes, NULL);
        if (started) pthread_detach(thread);
    }
    *out = latest;
    if (now_ms() - latest_at > STALE_MS) out->cpu = out->ram_gb = -1.0f;
    asked = true;
    pthread_cond_signal(&busy_wake);
    pthread_mutex_unlock(&busy_lock);
}
