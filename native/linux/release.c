#include "release.h"
#include "../shared/widget.h"
#include "idle.h"
#include "json.h"
#include "worker.h"
#include <curl/curl.h>
#include <glib.h>
#include <linux/close_range.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define PROJECT "Camilo404/BloodWidget"
#define LATEST "https://github.com/" PROJECT "/releases/latest"
#define DOWNLOADS "https://github.com/" PROJECT "/releases/download"
#define DETAILS "https://api.github.com/repos/" PROJECT "/releases/tags"
#define PROGRAM "blood-widget"
#define INSIDE "usr/bin/" PROGRAM
#define DAY_S (24 * 60 * 60)
#define RETRY_LATER_S (60 * 60)
#define ANSWER_S 10L
#define STALLED_S 30L
#define DETAILS_LIMIT (1024 * 1024)
#define PACKAGE_LIMIT (64 * 1024 * 1024)
#define PATH_ROOM 4096
#define DISMISSED 126

typedef struct { const char *family, *ending, *owns, *unpack, *install; } Packager;
typedef struct { char name[128], sha[65]; double size; } Asset;
typedef struct { FILE *file; GChecksum *sum; double size, done; } Arrival;

static const Packager packagers[] = {
    { "arch", ".pkg.tar.zst", "pacman -Qqo \"$1\" >/dev/null 2>&1", "bsdtar -xf \"$1\" -C \"$2\" " INSIDE, "exec pkexec pacman -U --noconfirm \"$1\"" },
    { "fedora", ".rpm", "rpm -qf \"$1\" >/dev/null 2>&1", "rpm2archive - < \"$1\" | tar -xz -C \"$2\" ./" INSIDE, "exec pkexec dnf install -y \"$1\"" },
    { "debian", ".deb", "dpkg -S \"$1\" >/dev/null 2>&1", "dpkg-deb -x \"$1\" \"$2\"", "exec pkexec apt-get install -y \"$1\"" },
};

static const char LOADS[] =
    "found=$(LD_TRACE_LOADED_OBJECTS=1 LD_WARN=1 LD_BIND_NOW=1 \"$1\" 2>&1) || exit 1\n"
    "case $found in *'not found'* | *'undefined symbol'*) exit 1 ;; esac";

static pthread_mutex_t release_lock = PTHREAD_MUTEX_INITIALIZER;
static ReleaseNumber newest = { -1, -1, -1 };
static double asked_at;
static atomic_int arriving;

bool own_program(char *out, size_t room) {
    ssize_t len = readlink("/proc/self/exe", out, room - 1);
    if (len <= 0 || (size_t)len >= room - 1) return false;
    out[len] = 0;
    char *gone = strstr(out, " (deleted)");
    if (gone && !gone[10]) *gone = 0;
    return true;
}

static bool release_in(const char *address, ReleaseNumber *out) {
    ReleaseNumber n;
    char rest;
    const char *tag = strstr(address, "/releases/tag/v");
    if (!tag || sscanf(tag, "/releases/tag/v%4d.%4d.%4d%c", &n.major, &n.minor, &n.patch, &rest) != 3) return false;
    if (n.major < 0 || n.minor < 0 || n.patch < 0) return false;
    *out = n;
    return true;
}

static CURL *open_web(const char *address) {
    CURL *web = curl_easy_init();
    if (!web) return NULL;
    curl_easy_setopt(web, CURLOPT_URL, address);
    curl_easy_setopt(web, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(web, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(web, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(web, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(web, CURLOPT_CONNECTTIMEOUT, ANSWER_S);
    curl_easy_setopt(web, CURLOPT_USERAGENT, "BloodWidget");
    return web;
}

static bool ask_release(ReleaseNumber *out) {
    char *address = NULL;
    CURL *web = open_web(LATEST);
    if (!web) return false;
    curl_easy_setopt(web, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(web, CURLOPT_TIMEOUT, ANSWER_S);
    bool ok = curl_easy_perform(web) == CURLE_OK && curl_easy_getinfo(web, CURLINFO_REDIRECT_URL, &address) == CURLE_OK
        && address && release_in(address, out);
    curl_easy_cleanup(web);
    return ok;
}

static void *look_once(void *unused) {
    (void)unused;
    ReleaseNumber found;
    bool ok = ask_release(&found);
    pthread_mutex_lock(&release_lock);
    if (ok) newest = found;
    else asked_at = now_ms() - (DAY_S - RETRY_LATER_S) * 1000.0;
    pthread_mutex_unlock(&release_lock);
    return NULL;
}

void widget_release(ReleaseNumber *out) {
    pthread_mutex_lock(&release_lock);
    *out = newest;
    bool due = asked_at == 0.0 || now_ms() - asked_at > DAY_S * 1000.0;
    if (due) asked_at = now_ms();
    pthread_mutex_unlock(&release_lock);
    if (due) start_worker(look_once);
}

static int run(const char *script, const char *first, const char *second) {
    char *line[] = { "/bin/sh", "-c", (char *)script, PROGRAM, (char *)first, (char *)second, NULL };
    int status = 0;
    if (!g_spawn_sync(NULL, line, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL, &status, NULL)) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool loads(const char *program) { return run(LOADS, program, NULL) == 0; }

static bool names(const char *words, const char *word) {
    size_t len = strlen(word);
    for (const char *at = words; at && *at; at += strspn(at, " ")) {
        size_t size = strcspn(at, " ");
        if (size == len && !strncmp(at, word, len)) return true;
        at += size;
    }
    return false;
}

static const Packager *packager_for(const char *id, const char *like) {
    for (size_t i = 0; i < sizeof packagers / sizeof *packagers; i++)
        if (names(id, packagers[i].family) || names(like, packagers[i].family)) return &packagers[i];
    return NULL;
}

static const Packager *own_packager(void) {
    char *id = g_get_os_info(G_OS_INFO_KEY_ID), *like = g_get_os_info("ID_LIKE");
    const Packager *found = packager_for(id, like);
    g_free(id);
    g_free(like);
    return found;
}

static bool can_replace(const char *program) {
    char *folder = g_path_get_dirname(program), *name = g_path_get_basename(program);
    bool can = !strcmp(name, PROGRAM) && !access(folder, W_OK);
    g_free(folder);
    g_free(name);
    return can;
}

static bool asset_in(const char *details, const char *ending, Asset *out) {
    static const char SAFE[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-";
    for (const char *a = first_in(value_of(details, "assets")); a; a = next_in(a)) {
        char digest[80];
        if (!text_of(a, "name", out->name, sizeof out->name) || out->name[strspn(out->name, SAFE)]) continue;
        if (!g_str_has_prefix(out->name, PROGRAM) || !g_str_has_suffix(out->name, ending)) continue;
        if (!text_of(a, "digest", digest, sizeof digest) || strncmp(digest, "sha256:", 7)) return false;
        if (strlen(digest) != 71 || strspn(digest + 7, "0123456789abcdef") != 64) return false;
        memcpy(out->sha, digest + 7, sizeof out->sha);
        out->size = number_of(a, "size");
        return out->size >= 1.0 && out->size <= PACKAGE_LIMIT;
    }
    return false;
}

static size_t keep_text(char *data, size_t one, size_t count, void *to) {
    GString *text = to;
    if (text->len + one * count > DETAILS_LIMIT) return 0;
    g_string_append_len(text, data, (gssize)(one * count));
    return one * count;
}

static bool find_asset(ReleaseNumber n, const char *ending, Asset *out) {
    char address[256];
    snprintf(address, sizeof address, DETAILS "/v%d.%d.%d", n.major, n.minor, n.patch);
    CURL *web = open_web(address);
    if (!web) return false;
    GString *text = g_string_new(NULL);
    curl_easy_setopt(web, CURLOPT_TIMEOUT, ANSWER_S);
    curl_easy_setopt(web, CURLOPT_WRITEFUNCTION, keep_text);
    curl_easy_setopt(web, CURLOPT_WRITEDATA, text);
    bool ok = curl_easy_perform(web) == CURLE_OK && asset_in(text->str, ending, out);
    curl_easy_cleanup(web);
    g_string_free(text, TRUE);
    return ok;
}

static int percent_of(double done, double whole) {
    int part = whole > 0.0 ? (int)(done * 100.0 / whole) : 1;
    return part < 1 ? 1 : part > 99 ? 99 : part;
}

static size_t keep_piece(char *data, size_t one, size_t count, void *to) {
    Arrival *a = to;
    size_t size = one * count;
    if (a->done + (double)size > a->size || fwrite(data, 1, size, a->file) != size) return 0;
    g_checksum_update(a->sum, (const guchar *)data, (gssize)size);
    a->done += (double)size;
    atomic_store(&arriving, percent_of(a->done, a->size));
    return size;
}

static bool download_package(ReleaseNumber n, const Asset *asset, const char *to) {
    char address[512];
    snprintf(address, sizeof address, DOWNLOADS "/v%d.%d.%d/%s", n.major, n.minor, n.patch, asset->name);
    CURL *web = open_web(address);
    if (!web) return false;
    Arrival a = { fopen(to, "we"), g_checksum_new(G_CHECKSUM_SHA256), asset->size, 0.0 };
    curl_easy_setopt(web, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(web, CURLOPT_MAXREDIRS, 4L);
    curl_easy_setopt(web, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(web, CURLOPT_LOW_SPEED_TIME, STALLED_S);
    curl_easy_setopt(web, CURLOPT_WRITEFUNCTION, keep_piece);
    curl_easy_setopt(web, CURLOPT_WRITEDATA, &a);
    bool ok = a.file && curl_easy_perform(web) == CURLE_OK;
    if (a.file) ok = !fclose(a.file) && ok;
    ok = ok && a.done == a.size && !strcmp(g_checksum_get_string(a.sum), asset->sha);
    g_checksum_free(a.sum);
    curl_easy_cleanup(web);
    return ok;
}

static bool replace_program(const char *fresh, const char *program) {
    char *bytes = NULL;
    gsize size = 0;
    bool ok = g_file_get_contents(fresh, &bytes, &size, NULL)
        && g_file_set_contents_full(program, bytes, (gssize)size, G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0755, NULL);
    g_free(bytes);
    return ok;
}

static void restart(const char *program) {
    close_range(3, ~0u, CLOSE_RANGE_CLOEXEC);
    execv(program, (char *[]){ (char *)program, NULL });
}

static void open_page(void) { run("exec setsid -f xdg-open \"$1\"", LATEST, NULL); }

static bool install_in(const char *folder, ReleaseNumber n, const char *program) {
    const Packager *by = own_packager();
    bool packaged = by && run(by->owns, program, NULL) == 0;
    if (!by || (!packaged && !can_replace(program))) return false;
    Asset asset;
    char *package = g_strconcat(folder, "/" PROGRAM, by->ending, NULL), *fresh = g_strconcat(folder, "/" INSIDE, NULL);
    bool ok = find_asset(n, by->ending, &asset) && download_package(n, &asset, package), dismissed = false;
    if (ok) atomic_store(&arriving, 100);
    if (ok && packaged) {
        int answer = run(by->install, package, NULL);
        dismissed = answer == DISMISSED;
        ok = !answer && loads(program);
    } else if (ok) ok = !run(by->unpack, package, folder) && loads(fresh) && replace_program(fresh, program);
    run("rm -rf -- \"$1\"", folder, NULL);
    g_free(package);
    g_free(fresh);
    if (ok) restart(program);
    return dismissed;
}

static void *install_release(void *unused) {
    (void)unused;
    char program[PATH_ROOM];
    pthread_mutex_lock(&release_lock);
    ReleaseNumber n = newest;
    pthread_mutex_unlock(&release_lock);
    char *folder = g_strconcat(g_get_user_cache_dir(), "/BloodWidget-update-XXXXXX", NULL);
    g_mkdir_with_parents(g_get_user_cache_dir(), 0700);
    if (n.major < 0 || !own_program(program, sizeof program) || !g_mkdtemp(folder) || !install_in(folder, n, program)) open_page();
    rmdir(folder);
    g_free(folder);
    atomic_store(&arriving, 0);
    return NULL;
}

int widget_arriving(void) { return atomic_load(&arriving); }

void widget_install_release(void) {
    int idle = 0;
    if (!atomic_compare_exchange_strong(&arriving, &idle, 1)) return;
    if (start_worker(install_release)) return;
    atomic_store(&arriving, 0);
    open_page();
}
