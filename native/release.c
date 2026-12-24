#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <wchar.h>

#define HOST L"github.com"
#define LATEST L"/Camilo404/BloodWidget/releases/latest"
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

static BOOL ask_release(ReleaseNumber *out) {
    WCHAR address[512] = L"";
    DWORD size = sizeof address - sizeof *address, never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    BOOL ok = FALSE;
    HINTERNET web = WinHttpOpen(L"BloodWidget", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    HINTERNET host = web ? WinHttpConnect(web, HOST, INTERNET_DEFAULT_HTTPS_PORT, 0) : NULL;
    HINTERNET ask = host ? WinHttpOpenRequest(host, L"HEAD", LATEST, NULL, NULL, NULL, WINHTTP_FLAG_SECURE) : NULL;
    if (ask && WinHttpSetTimeouts(ask, ANSWER_MS, ANSWER_MS, ANSWER_MS, ANSWER_MS)
        && WinHttpSetOption(ask, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never)
        && WinHttpSendRequest(ask, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(ask, NULL)
        && WinHttpQueryHeaders(ask, WINHTTP_QUERY_LOCATION, NULL, address, &size, NULL)) ok = release_in(address, out);
    if (ask) WinHttpCloseHandle(ask);
    if (host) WinHttpCloseHandle(host);
    if (web) WinHttpCloseHandle(web);
    return ok;
}

static DWORD WINAPI follow_releases(void *unused) {
    (void)unused;
    for (ULONGLONG next = 0;;) {
        WaitForSingleObject(release_wake, INFINITE);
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

void widget_open_release(void) { ShellExecuteW(NULL, L"open", L"https://" HOST LATEST, NULL, NULL, SW_SHOWNORMAL); }
