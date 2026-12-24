#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <wchar.h>

#define HOST L"github.com"
#define LATEST L"/Camilo404/BloodWidget/releases/latest"
#define DOWNLOADS L"/Camilo404/BloodWidget/releases/download"
#define PORT INTERNET_DEFAULT_HTTPS_PORT
#define SAFE WINHTTP_FLAG_SECURE
#define SETUP L"BloodWidget-Setup.exe"
#define SETUP_LIMIT (64u * 1024 * 1024)
#define DAY_MS (24ull * 60 * 60 * 1000)
#define RETRY_LATER_MS (60ull * 60 * 1000)
#define ANSWER_MS 10000

typedef struct { int major, minor, patch; } ReleaseNumber;

static SRWLOCK release_lock = SRWLOCK_INIT;
static ReleaseNumber newest_release = { -1, -1, -1 };
static HANDLE release_wake;

static BOOL release_in(const WCHAR *address, ReleaseNumber *out) {
    ReleaseNumber n;
    WCHAR rest;
    const WCHAR *tag = wcsstr(address, L"/releases/tag/v");
    if (!tag || swscanf_s(tag, L"/releases/tag/v%4d.%4d.%4d%c", &n.major, &n.minor, &n.patch, &rest, 1u) != 3) return FALSE;
    if (n.major < 0 || n.minor < 0 || n.patch < 0) return FALSE;
    *out = n;
    return TRUE;
}

typedef struct { HINTERNET web, host, ask; } Request;

static void end_request(Request *r) {
    if (r->ask) WinHttpCloseHandle(r->ask);
    if (r->host) WinHttpCloseHandle(r->host);
    if (r->web) WinHttpCloseHandle(r->web);
}

static BOOL send_request(Request *r, const WCHAR *verb, const WCHAR *path, BOOL follow) {
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    ZeroMemory(r, sizeof *r);
    r->web = WinHttpOpen(L"BloodWidget", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    r->host = r->web ? WinHttpConnect(r->web, HOST, PORT, 0) : NULL;
    r->ask = r->host ? WinHttpOpenRequest(r->host, verb, path, NULL, NULL, NULL, SAFE) : NULL;
    return r->ask && WinHttpSetTimeouts(r->ask, ANSWER_MS, ANSWER_MS, ANSWER_MS, ANSWER_MS)
        && (follow || WinHttpSetOption(r->ask, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never))
        && WinHttpSendRequest(r->ask, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(r->ask, NULL);
}

static BOOL ask_release(ReleaseNumber *out) {
    WCHAR address[512] = L"";
    DWORD size = sizeof address - sizeof *address;
    Request r;
    BOOL ok = send_request(&r, L"HEAD", LATEST, FALSE)
        && WinHttpQueryHeaders(r.ask, WINHTTP_QUERY_LOCATION, NULL, address, &size, NULL) && release_in(address, out);
    end_request(&r);
    return ok;
}

static volatile LONG arriving;

static BOOL setup_path(WCHAR *out, size_t room) {
    WCHAR base[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (!len || len >= MAX_PATH || swprintf(out, room, L"%ls\\BloodWidget", base) < 0) return FALSE;
    CreateDirectoryW(out, NULL);
    return swprintf(out, room, L"%ls\\BloodWidget\\" SETUP, base) > 0;
}

/* An update leaves its installer behind, still running when this program opens. */
static BOOL clean_up(void) {
    WCHAR path[MAX_PATH + 64];
    if (InterlockedOr(&arriving, 0) || !setup_path(path, ARRAYSIZE(path))) return FALSE;
    return DeleteFileW(path) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

static DWORD WINAPI follow_releases(void *unused) {
    (void)unused;
    BOOL clean = FALSE;
    for (ULONGLONG next = 0;;) {
        WaitForSingleObject(release_wake, INFINITE);
        if (!clean) clean = clean_up();
        if (GetTickCount64() < next) continue;
        ReleaseNumber found;
        BOOL ok = ask_release(&found);
        next = GetTickCount64() + (ok ? DAY_MS : RETRY_LATER_MS);
        if (!ok) continue;
        AcquireSRWLockExclusive(&release_lock);
        newest_release = found;
        ReleaseSRWLockExclusive(&release_lock);
    }
}

void widget_release(ReleaseNumber *out) {
    static BOOL started;
    if (!started) {
        started = TRUE;
        release_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        HANDLE thread = release_wake ? CreateThread(NULL, 0, follow_releases, NULL, 0, NULL) : NULL;
        if (thread) CloseHandle(thread);
    }
    AcquireSRWLockShared(&release_lock);
    *out = newest_release;
    ReleaseSRWLockShared(&release_lock);
    if (release_wake) SetEvent(release_wake);
}

static void open_page(void) { ShellExecuteW(NULL, L"open", L"https://" HOST LATEST, NULL, NULL, SW_SHOWNORMAL); }

static BOOL is_installed(void) {
    WCHAR path[MAX_PATH + 16];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    WCHAR *slash = len && len < MAX_PATH ? wcsrchr(path, L'\\') : NULL;
    if (!slash) return FALSE;
    wcscpy_s(slash + 1, 16, L"unins000.exe");
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static LONG percent_of(DWORD done, DWORD whole) {
    LONG part = whole ? (LONG)((ULONGLONG)done * 100 / whole) : 1;
    return part < 1 ? 1 : part > 99 ? 99 : part;
}

static BOOL save_answer(HINTERNET ask, HANDLE file) {
    static BYTE piece[64 * 1024];
    DWORD status = 0, whole = 0, size = sizeof status, done = 0, got, put;
    if (!WinHttpQueryHeaders(ask, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL) || status != 200) return FALSE;
    size = sizeof whole;
    if (!WinHttpQueryHeaders(ask, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, NULL, &whole, &size, NULL)) return FALSE;
    if (whole < 2 || whole > SETUP_LIMIT) return FALSE;
    while (WinHttpReadData(ask, piece, sizeof piece, &got)) {
        if (!got) return done == whole;
        if (!done && (got < 2 || piece[0] != 'M' || piece[1] != 'Z')) return FALSE;
        if (got > whole - done || !WriteFile(file, piece, got, &put, NULL) || put != got) return FALSE;
        done += got;
        InterlockedExchange(&arriving, percent_of(done, whole));
    }
    return FALSE;
}

static BOOL download_setup(ReleaseNumber n, const WCHAR *to) {
    WCHAR path[256];
    Request r;
    if (swprintf(path, ARRAYSIZE(path), DOWNLOADS L"/v%d.%d.%d/" SETUP, n.major, n.minor, n.patch) < 0) return FALSE;
    HANDLE file = CreateFileW(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = send_request(&r, L"GET", path, TRUE) && save_answer(r.ask, file);
    end_request(&r);
    CloseHandle(file);
    if (!ok) DeleteFileW(to);
    return ok;
}

/* The installer closes this program. If it ends and the program is still here, the update failed. */
static void run_setup(const WCHAR *path) {
    WCHAR line[MAX_PATH + 128];
    STARTUPINFOW start = { .cb = sizeof start };
    PROCESS_INFORMATION setup;
    if (swprintf(line, ARRAYSIZE(line), L"\"%ls\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /UPDATE=1", path) < 0) return;
    if (!CreateProcessW(path, line, NULL, NULL, FALSE, 0, NULL, NULL, &start, &setup)) return;
    CloseHandle(setup.hThread);
    WaitForSingleObject(setup.hProcess, INFINITE);
    CloseHandle(setup.hProcess);
}

static DWORD WINAPI install_release(void *unused) {
    (void)unused;
    WCHAR path[MAX_PATH + 64];
    AcquireSRWLockShared(&release_lock);
    ReleaseNumber n = newest_release;
    ReleaseSRWLockShared(&release_lock);
    if (n.major >= 0 && setup_path(path, ARRAYSIZE(path)) && download_setup(n, path)) {
        InterlockedExchange(&arriving, 100);
        run_setup(path);
        DeleteFileW(path);
    }
    open_page();
    InterlockedExchange(&arriving, 0);
    return 0;
}

int widget_arriving(void) { return InterlockedOr(&arriving, 0); }

void widget_install_release(void) {
    if (!is_installed()) { open_page(); return; }
    if (InterlockedCompareExchange(&arriving, 1, 0)) return;
    HANDLE thread = CreateThread(NULL, 0, install_release, NULL, 0, NULL);
    if (thread) { CloseHandle(thread); return; }
    InterlockedExchange(&arriving, 0);
    open_page();
}
