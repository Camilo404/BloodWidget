#include <winsock2.h>
#include <windows.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include "network.h"

#define CARDS 32

typedef struct { ULONG64 id, in, out; } Card;

static DWORD (WINAPI *get_table)(MIB_IF_TABLE2 **);
static void (WINAPI *free_table)(void *);

static BOOL load_library(void) {
    static BOOL tried;
    if (!tried) {
        tried = TRUE;
        HMODULE lib = LoadLibraryExW(L"iphlpapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (lib) {
            *(FARPROC *)&get_table = GetProcAddress(lib, "GetIfTable2");
            *(FARPROC *)&free_table = GetProcAddress(lib, "FreeMibTable");
        }
    }
    return get_table && free_table;
}

static BOOL is_real_card(const MIB_IF_ROW2 *row) {
    return row->InterfaceAndOperStatusFlags.HardwareInterface && !row->InterfaceAndOperStatusFlags.FilterInterface
        && row->Type != IF_TYPE_SOFTWARE_LOOPBACK && row->OperStatus == IfOperStatusUp;
}

static unsigned int list_cards(Card *out) {
    MIB_IF_TABLE2 *table = NULL;
    unsigned int n = 0;
    if (!load_library() || get_table(&table) != NO_ERROR) return 0;
    for (ULONG i = 0; i < table->NumEntries && n < CARDS; i++) {
        const MIB_IF_ROW2 *row = &table->Table[i];
        if (is_real_card(row)) out[n++] = (Card){ row->InterfaceLuid.Value, row->InOctets, row->OutOctets };
    }
    free_table(table);
    return n;
}

int network_read(float *down, float *up) {
    static Card last[CARDS];
    static unsigned int last_count;
    static LARGE_INTEGER last_at;
    Card now[CARDS];
    LARGE_INTEGER at, tick;
    ULONG64 in = 0, out = 0;
    BOOL known = FALSE;
    unsigned int count = list_cards(now);
    QueryPerformanceCounter(&at);
    QueryPerformanceFrequency(&tick);
    double seconds = (double)(at.QuadPart - last_at.QuadPart) / (double)tick.QuadPart;
    for (unsigned int i = 0; i < count; i++) {
        for (unsigned int k = 0; k < last_count; k++) {
            if (now[i].id != last[k].id || now[i].in < last[k].in || now[i].out < last[k].out) continue;
            in += now[i].in - last[k].in;
            out += now[i].out - last[k].out;
            known = TRUE;
        }
    }
    CopyMemory(last, now, count * sizeof *now);
    last_count = count;
    last_at = at;
    if (!known || seconds <= 0.0) return 0;
    *down = (float)((double)in / seconds);
    *up = (float)((double)out / seconds);
    return 1;
}
