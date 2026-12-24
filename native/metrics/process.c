#include <windows.h>
#include <stdlib.h>
#include <wchar.h>

#define EVERY_MS 900
#define STALE_MS 3000
#define FIRST_MS 400
#define NAME_ROOM 14
#define PROCESS_LIST 5
#define TOO_SMALL ((LONG)0xc0000004)

typedef struct {
    float cpu, ram_gb;
    unsigned int cpu_len, ram_len;
    unsigned char cpu_name[48], ram_name[48];
} BusyProcesses;

typedef struct {
    ULONG next, threads;
    LONGLONG own_memory;
    ULONG faults, most_threads;
    ULONGLONG cycles;
    LONGLONG created, user, kernel;
    USHORT name_bytes, name_room;
    WCHAR *name;
    LONG priority;
    HANDLE id;
} ProcessEntry;

typedef struct { HANDLE id; LONGLONG created, used; } Spent;
typedef struct { const WCHAR *name; int len; LONGLONG used, memory; } Program;
typedef struct { Spent *items; unsigned int count; ULONGLONG at; } Sampled;

static const float GB = 1024.0f * 1024.0f * 1024.0f;

static LONG (WINAPI *ask_system)(int, void *, ULONG, ULONG *);
static SRWLOCK lock = SRWLOCK_INIT;
static BusyProcesses latest = { .cpu = -1.0f, .ram_gb = -1.0f };
static ULONGLONG latest_at;
static HANDLE wake;

static const ProcessEntry *entry_after(const ProcessEntry *p) {
    return p->next ? (const ProcessEntry *)((const BYTE *)p + p->next) : NULL;
}

static const ProcessEntry *list_processes(void) {
    static void *room;
    static ULONG size = 512 * 1024;
    for (int tries = 0; tries < 6; tries++) {
        ULONG needed = 0;
        if (!room && !(room = malloc(size))) return NULL;
        LONG status = ask_system(PROCESS_LIST, room, size, &needed);
        if (status == 0) return room;
        if (status != TOO_SMALL) return NULL;
        free(room);
        room = NULL;
        size = max(size, needed) + 128 * 1024;
    }
    return NULL;
}

static LONGLONG spent_since(const Sampled *last, const ProcessEntry *p) {
    LONGLONG used = p->user + p->kernel;
    for (unsigned int i = 0; i < last->count; i++)
        if (last->items[i].id == p->id && last->items[i].created == p->created) return max(used - last->items[i].used, 0);
    return used;
}

static Program *program_of(Program *all, unsigned int *count, const ProcessEntry *p) {
    int len = p->name_bytes / 2;
    if (len > 4 && !_wcsnicmp(p->name + len - 4, L".exe", 4)) len -= 4;
    for (unsigned int i = 0; i < *count; i++)
        if (all[i].len == len && !_wcsnicmp(all[i].name, p->name, (size_t)len)) return &all[i];
    all[*count] = (Program){ .name = p->name, .len = len };
    return &all[(*count)++];
}

static unsigned int write_name(const Program *p, unsigned char *out, int room) {
    WCHAR text[NAME_ROOM];
    int len = min(p->len, NAME_ROOM);
    CopyMemory(text, p->name, (size_t)len * sizeof *text);
    if (p->len > NAME_ROOM) {
        if (IS_HIGH_SURROGATE(text[NAME_ROOM - 2])) len--;
        text[len - 1] = 0x2026;
    }
    return (unsigned int)max(WideCharToMultiByte(CP_UTF8, 0, text, len, (char *)out, room, NULL, NULL), 0);
}

static BOOL sample(Sampled *last, BusyProcesses *out) {
    const ProcessEntry *first = list_processes();
    ULONGLONG at = GetTickCount64();
    unsigned int total = 0, seen = 0, programs = 0;
    if (!first) return FALSE;
    for (const ProcessEntry *p = first; p; p = entry_after(p)) total++;
    Spent *now = malloc(total * sizeof *now);
    Program *all = malloc(total * sizeof *all);
    if (!now || !all) {
        free(now);
        free(all);
        return FALSE;
    }
    for (const ProcessEntry *p = first; p; p = entry_after(p)) {
        if (!p->id || !p->name_bytes) continue;
        now[seen++] = (Spent){ p->id, p->created, p->user + p->kernel };
        Program *program = program_of(all, &programs, p);
        program->memory += p->own_memory;
        if (last->items) program->used += spent_since(last, p);
    }
    const Program *cpu = all, *ram = all;
    for (unsigned int i = 1; i < programs; i++) {
        if (all[i].used > cpu->used) cpu = &all[i];
        if (all[i].memory > ram->memory) ram = &all[i];
    }
    ZeroMemory(out, sizeof *out);
    out->cpu = out->ram_gb = -1.0f;
    if (programs) {
        out->ram_gb = (float)ram->memory / GB;
        out->ram_len = write_name(ram, out->ram_name, sizeof out->ram_name);
        if (last->items && at > last->at) {
            double all_time = (double)(at - last->at) * 10000.0 * (double)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
            out->cpu = (float)min(100.0 * (double)cpu->used / all_time, 100.0);
            out->cpu_len = write_name(cpu, out->cpu_name, sizeof out->cpu_name);
        }
    }
    free(all);
    free(last->items);
    *last = (Sampled){ now, seen, at };
    return TRUE;
}

static DWORD WINAPI follow_processes(void *unused) {
    (void)unused;
    Sampled last = { 0 };
    BusyProcesses now;
    HMODULE lib = GetModuleHandleW(L"ntdll.dll");
    if (lib) *(FARPROC *)&ask_system = GetProcAddress(lib, "NtQuerySystemInformation");
    if (!ask_system) return 0;
    for (;;) {
        WaitForSingleObject(wake, INFINITE);
        ULONGLONG since = GetTickCount64() - last.at;
        if (last.items && since < EVERY_MS) continue;
        if (!last.items || since > STALE_MS) {
            if (!sample(&last, &now)) continue;
            Sleep(FIRST_MS);
        }
        if (!sample(&last, &now)) continue;
        AcquireSRWLockExclusive(&lock);
        latest = now;
        latest_at = GetTickCount64();
        ReleaseSRWLockExclusive(&lock);
    }
}

void widget_busiest(BusyProcesses *out) {
    static BOOL started;
    if (!started) {
        started = TRUE;
        wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        HANDLE thread = wake ? CreateThread(NULL, 0, follow_processes, NULL, 0, NULL) : NULL;
        if (thread) CloseHandle(thread);
    }
    AcquireSRWLockShared(&lock);
    *out = latest;
    if (GetTickCount64() - latest_at > STALE_MS) out->cpu = out->ram_gb = -1.0f;
    ReleaseSRWLockShared(&lock);
    if (wake) SetEvent(wake);
}
