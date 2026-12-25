#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <wchar.h>

static const CLSID LINK_CLASS = { 0x00021401, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID LINK_ID = { 0x000214f9, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID FILE_ID = { 0x0000010b, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID STARTUP_FOLDER = { 0xb97d20bb, 0xf46a, 0x4c97, { 0xba, 0x10, 0x5e, 0x36, 0x08, 0x43, 0x08, 0x54 } };

typedef HRESULT (WINAPI *GetFolder)(const GUID *, DWORD, HANDLE, WCHAR **);

static BOOL link_path(WCHAR *out, size_t room) {
    HMODULE shell = LoadLibraryExW(L"shell32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    GetFolder get = shell ? (GetFolder)(void *)GetProcAddress(shell, "SHGetKnownFolderPath") : NULL;
    WCHAR *folder = NULL;
    BOOL ok = get && SUCCEEDED(get(&STARTUP_FOLDER, 0, NULL, &folder)) && swprintf(out, room, L"%ls\\Blood Widget.lnk", folder) > 0;
    CoTaskMemFree(folder);
    if (shell) FreeLibrary(shell);
    return ok;
}

static BOOL opens_this_program(const WCHAR *path) {
    WCHAR exe[MAX_PATH] = L"", target[MAX_PATH] = L"";
    IShellLinkW *link = NULL;
    IPersistFile *file = NULL;
    DWORD len = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES || !len || len >= MAX_PATH) return FALSE;
    BOOL same = FALSE, entered = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
    if (SUCCEEDED(CoCreateInstance(&LINK_CLASS, NULL, CLSCTX_INPROC_SERVER, &LINK_ID, (void **)&link))) {
        if (SUCCEEDED(IShellLinkW_QueryInterface(link, &FILE_ID, (void **)&file))) {
            same = SUCCEEDED(IPersistFile_Load(file, path, STGM_READ))
                && IShellLinkW_GetPath(link, target, MAX_PATH, NULL, 0) == S_OK && !_wcsicmp(target, exe);
            IPersistFile_Release(file);
        }
        IShellLinkW_Release(link);
    }
    if (entered) CoUninitialize();
    return same;
}

static BOOL write_link(const WCHAR *path) {
    WCHAR exe[MAX_PATH], folder[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!len || len >= MAX_PATH) return FALSE;
    wcscpy_s(folder, MAX_PATH, exe);
    WCHAR *slash = wcsrchr(folder, L'\\');
    if (slash) *slash = 0;
    IShellLinkW *link = NULL;
    IPersistFile *file = NULL;
    BOOL ok = FALSE, entered = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
    if (SUCCEEDED(CoCreateInstance(&LINK_CLASS, NULL, CLSCTX_INPROC_SERVER, &LINK_ID, (void **)&link))) {
        if (SUCCEEDED(IShellLinkW_SetPath(link, exe)) && SUCCEEDED(IShellLinkW_SetWorkingDirectory(link, folder))
            && SUCCEEDED(IShellLinkW_QueryInterface(link, &FILE_ID, (void **)&file))) {
            ok = SUCCEEDED(IPersistFile_Save(file, path, TRUE));
            IPersistFile_Release(file);
        }
        IShellLinkW_Release(link);
    }
    if (entered) CoUninitialize();
    return ok;
}

int widget_english(void) { return PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_SPANISH; }

int widget_autostart(void) {
    WCHAR path[1024];
    return link_path(path, ARRAYSIZE(path)) && opens_this_program(path);
}

int widget_set_autostart(int on) {
    WCHAR path[1024];
    if (!link_path(path, ARRAYSIZE(path))) return 0;
    return on ? write_link(path) : DeleteFileW(path) != 0;
}
