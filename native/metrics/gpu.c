#define COBJMACROS
#include <windows.h>
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <stdlib.h>
#include <wchar.h>
typedef LONG NTSTATUS;
#include <d3dkmthk.h>
#include "gpu.h"

#define ENGINES 64
#define STALE_MS 3500
#define SEARCH_MS 30000
#define MICROSOFT 0x1414
#define OWN_MEMORY (512ull * 1024 * 1024)

static const IID FACTORY_ID = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
static const float GB = 1024.0f * 1024.0f * 1024.0f;

static HRESULT (WINAPI *make_factory)(REFIID, void **);
static PDH_STATUS (WINAPI *open_query)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
static PDH_STATUS (WINAPI *add_counter)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
static PDH_STATUS (WINAPI *collect)(PDH_HQUERY);
static PDH_STATUS (WINAPI *read_array)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
static NTSTATUS (WINAPI *open_adapter)(D3DKMT_OPENADAPTERFROMLUID *);
static NTSTATUS (WINAPI *ask_adapter)(const D3DKMT_QUERYADAPTERINFO *);
static NTSTATUS (WINAPI *close_adapter)(const D3DKMT_CLOSEADAPTER *);

static SRWLOCK lock = SRWLOCK_INIT;
static GpuReading latest = { .use = NO_READING };
static ULONGLONG latest_at;
static HANDLE wake;

typedef struct {
    BOOL found, shares_memory;
    LUID luid;
    WCHAR tag[40];
    float total_gb;
} Adapter;

typedef struct { PDH_FMT_COUNTERVALUE_ITEM_W *items; DWORD room, count; } Readings;

static BOOL load_libraries(void) {
    HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE pdh = LoadLibraryExW(L"pdh.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE gdi = LoadLibraryExW(L"gdi32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dxgi || !pdh) return FALSE;
    *(FARPROC *)&make_factory = GetProcAddress(dxgi, "CreateDXGIFactory1");
    *(FARPROC *)&open_query = GetProcAddress(pdh, "PdhOpenQueryW");
    *(FARPROC *)&add_counter = GetProcAddress(pdh, "PdhAddEnglishCounterW");
    *(FARPROC *)&collect = GetProcAddress(pdh, "PdhCollectQueryData");
    *(FARPROC *)&read_array = GetProcAddress(pdh, "PdhGetFormattedCounterArrayW");
    if (gdi) {
        *(FARPROC *)&open_adapter = GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid");
        *(FARPROC *)&ask_adapter = GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
        *(FARPROC *)&close_adapter = GetProcAddress(gdi, "D3DKMTCloseAdapter");
    }
    return make_factory && open_query && add_counter && collect && read_array;
}

static BOOL find_adapter(Adapter *out) {
    IDXGIFactory1 *factory = NULL;
    IDXGIAdapter1 *adapter = NULL;
    SIZE_T most = 0;
    ZeroMemory(out, sizeof *out);
    if (FAILED(make_factory(&FACTORY_ID, (void **)&factory))) return FALSE;
    for (UINT i = 0; SUCCEEDED(IDXGIFactory1_EnumAdapters1(factory, i, &adapter)); i++) {
        DXGI_ADAPTER_DESC1 d;
        HRESULT hr = IDXGIAdapter1_GetDesc1(adapter, &d);
        IDXGIAdapter1_Release(adapter);
        if (FAILED(hr) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || d.VendorId == MICROSOFT) continue;
        if (out->found && d.DedicatedVideoMemory <= most) continue;
        most = d.DedicatedVideoMemory;
        out->found = TRUE;
        out->luid = d.AdapterLuid;
        out->shares_memory = most < OWN_MEMORY;
        out->total_gb = (float)(out->shares_memory ? d.SharedSystemMemory : most) / GB;
        swprintf(out->tag, ARRAYSIZE(out->tag), L"luid_0x%08lX_0x%08lX_", (unsigned long)d.AdapterLuid.HighPart, d.AdapterLuid.LowPart);
    }
    IDXGIFactory1_Release(factory);
    return TRUE;
}

static BOOL read_all(PDH_HCOUNTER counter, DWORD format, Readings *r) {
    for (int tries = 0; tries < 3; tries++) {
        DWORD size = r->room;
        PDH_STATUS status = read_array(counter, format, &size, &r->count, r->items);
        if (status == ERROR_SUCCESS) return r->items != NULL;
        if (status != (PDH_STATUS)PDH_MORE_DATA) return FALSE;
        size += size / 4;
        void *more = realloc(r->items, size);
        if (!more) return FALSE;
        r->items = more;
        r->room = size;
    }
    return FALSE;
}

static BOOL belongs(const PDH_FMT_COUNTERVALUE_ITEM_W *item, const Adapter *a) {
    DWORD status = item->FmtValue.CStatus;
    return (status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA) && wcsstr(item->szName, a->tag);
}

static float busiest_engine(PDH_HCOUNTER counter, const Adapter *a, Readings *r) {
    double use[ENGINES] = { 0 }, most = 0.0;
    if (!read_all(counter, PDH_FMT_DOUBLE, r)) return NO_READING;
    for (DWORD i = 0; i < r->count; i++) {
        const WCHAR *at = belongs(&r->items[i], a) ? wcsstr(r->items[i].szName, L"_eng_") : NULL;
        unsigned long engine = at ? wcstoul(at + 5, NULL, 10) : ENGINES;
        if (engine >= ENGINES) continue;
        use[engine] += r->items[i].FmtValue.doubleValue;
        most = max(most, use[engine]);
    }
    return (float)min(most, 100.0);
}

static BOOL memory_used(PDH_HCOUNTER counter, const Adapter *a, Readings *r, float *gb) {
    BOOL seen = FALSE;
    LONGLONG bytes = 0;
    if (!read_all(counter, PDH_FMT_LARGE, r)) return FALSE;
    for (DWORD i = 0; i < r->count; i++) {
        if (!belongs(&r->items[i], a)) continue;
        seen = TRUE;
        bytes += r->items[i].FmtValue.largeValue;
    }
    *gb = (float)bytes / GB;
    return seen;
}

static float temperature(const Adapter *a) {
    if (!open_adapter || !ask_adapter || !close_adapter) return 0.0f;
    D3DKMT_OPENADAPTERFROMLUID opened = { .AdapterLuid = a->luid };
    if (open_adapter(&opened) != 0) return 0.0f;
    D3DKMT_ADAPTER_PERFDATA data = { 0 };
    D3DKMT_QUERYADAPTERINFO ask = {
        .hAdapter = opened.hAdapter, .Type = KMTQAITYPE_ADAPTERPERFDATA,
        .pPrivateDriverData = &data, .PrivateDriverDataSize = sizeof data,
    };
    BOOL ok = ask_adapter(&ask) == 0;
    D3DKMT_CLOSEADAPTER done = { .hAdapter = opened.hAdapter };
    close_adapter(&done);
    return ok && data.Temperature < 1500 ? (float)data.Temperature / 10.0f : 0.0f;
}

static void publish(const GpuReading *now) {
    AcquireSRWLockExclusive(&lock);
    latest = *now;
    latest_at = GetTickCount64();
    ReleaseSRWLockExclusive(&lock);
}

static DWORD WINAPI follow_gpu(void *unused) {
    (void)unused;
    PDH_HQUERY query = NULL;
    PDH_HCOUNTER engines = NULL, own = NULL, borrowed = NULL;
    Adapter adapter = { 0 };
    Readings readings = { 0 };
    BOOL primed = FALSE, lost = TRUE, searched = FALSE;
    ULONGLONG next_search = 0;
    if (!load_libraries() || open_query(NULL, 0, &query) != ERROR_SUCCESS) return 0;
    add_counter(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &engines);
    add_counter(query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &own);
    add_counter(query, L"\\GPU Adapter Memory(*)\\Shared Usage", 0, &borrowed);
    for (;;) {
        WaitForSingleObject(wake, INFINITE);
        ULONGLONG t = GetTickCount64();
        if (lost && t >= next_search) {
            next_search = t + SEARCH_MS;
            searched = find_adapter(&adapter);
        }
        GpuReading now = { .use = NO_READING, .missing = searched && !adapter.found };
        if (adapter.found) {
            BOOL collected = collect(query) == ERROR_SUCCESS;
            lost = !collected || !memory_used(adapter.shares_memory ? borrowed : own, &adapter, &readings, &now.used_gb);
            if (!lost) {
                now.total_gb = adapter.total_gb;
                now.temp = temperature(&adapter);
                if (primed) now.use = busiest_engine(engines, &adapter, &readings);
            }
            primed = collected;
        }
        publish(&now);
    }
}

void gpu_counters_read(GpuReading *out) {
    static BOOL started;
    if (!started) {
        started = TRUE;
        wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        HANDLE thread = wake ? CreateThread(NULL, 0, follow_gpu, NULL, 0, NULL) : NULL;
        if (thread) CloseHandle(thread);
    }
    AcquireSRWLockShared(&lock);
    *out = latest;
    if (GetTickCount64() - latest_at > STALE_MS) out->use = NO_READING;
    ReleaseSRWLockShared(&lock);
    if (wake) SetEvent(wake);
}
