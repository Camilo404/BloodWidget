#include "idle.h"
#include <curl/curl.h>
#include <errno.h>
#include <pthread.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define LATEST "https://github.com/Camilo404/BloodWidget/releases/latest"
#define DAY_S (24 * 60 * 60)
#define RETRY_LATER_S (60 * 60)
#define ANSWER_S 10L
#define PATH_ROOM 4096

extern char **environ;

typedef struct { int major, minor, patch; } ReleaseNumber;

int widget_english(void) {
    const char *names[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
    for (int i = 0; i < 3; i++) {
        const char *tongue = getenv(names[i]);
        if (tongue && tongue[0]) return strncmp(tongue, "es", 2) != 0;
    }
    return 1;
}

static bool entry_path(char *out, size_t room, bool make) {
    const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char folder[PATH_ROOM];
    int len = config && config[0] == '/' ? snprintf(folder, sizeof folder, "%s", config) : home ? snprintf(folder, sizeof folder, "%s/.config", home) : -1;
    if (len < 0 || (size_t)len + 16 > sizeof folder) return false;
    if (make) mkdir(folder, 0700);
    strcat(folder, "/autostart");
    if (make && mkdir(folder, 0755) && errno != EEXIST) return false;
    len = snprintf(out, room, "%s/blood-widget.desktop", folder);
    return len > 0 && (size_t)len < room;
}

/* The Exec line of a desktop entry quotes a path, and the entry itself escapes the quoting. */
static bool exec_line(char *out, size_t room) {
    char exe[PATH_ROOM];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (len <= 0 || (size_t)len >= sizeof exe - 1 || room < 4 * (size_t)len + 16) return false;
    exe[len] = 0;
    char *gone = strstr(exe, " (deleted)");
    if (gone && !gone[10]) *gone = 0;
    char *to = stpcpy(out, "Exec=\"");
    for (const char *c = exe; *c; c++) {
        if ((unsigned char)*c < 32) return false;
        if (*c == '\\') to = stpcpy(to, "\\\\\\\\");
        else if (strchr("\"`$", *c)) { to = stpcpy(to, "\\\\"); *to++ = *c; }
        else if (*c == '%') to = stpcpy(to, "%%");
        else *to++ = *c;
    }
    strcpy(to, "\"\n");
    return true;
}

int widget_autostart(void) {
    char path[PATH_ROOM + 32], want[4 * PATH_ROOM + 32], line[4 * PATH_ROOM + 32];
    if (!entry_path(path, sizeof path, false) || !exec_line(want, sizeof want)) return 0;
    FILE *f = fopen(path, "re");
    bool found = false;
    while (f && !found && fgets(line, sizeof line, f)) found = !strcmp(line, want);
    if (f) fclose(f);
    return found;
}

int widget_set_autostart(int on) {
    char path[PATH_ROOM + 32], exec[4 * PATH_ROOM + 32];
    if (!entry_path(path, sizeof path, on)) return 0;
    if (!on) return unlink(path) == 0;
    if (!exec_line(exec, sizeof exec)) return 0;
    FILE *f = fopen(path, "we");
    if (!f) return 0;
    bool ok = fprintf(f, "[Desktop Entry]\nType=Application\nName=BloodWidget\n%sX-GNOME-Autostart-enabled=true\n", exec) > 0;
    return (fclose(f) == 0) && ok;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ReleaseNumber newest = { -1, -1, -1 };

static bool release_in(const char *address, ReleaseNumber *out) {
    ReleaseNumber n;
    char rest;
    const char *tag = strstr(address, "/releases/tag/v");
    if (!tag || sscanf(tag, "/releases/tag/v%4d.%4d.%4d%c", &n.major, &n.minor, &n.patch, &rest) != 3) return false;
    if (n.major < 0 || n.minor < 0 || n.patch < 0) return false;
    *out = n;
    return true;
}

static bool ask_release(ReleaseNumber *out) {
    char *address = NULL;
    CURL *web = curl_easy_init();
    if (!web) return false;
    curl_easy_setopt(web, CURLOPT_URL, LATEST);
    curl_easy_setopt(web, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(web, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(web, CURLOPT_TIMEOUT, ANSWER_S);
    curl_easy_setopt(web, CURLOPT_USERAGENT, "BloodWidget");
    bool ok = curl_easy_perform(web) == CURLE_OK && curl_easy_getinfo(web, CURLINFO_REDIRECT_URL, &address) == CURLE_OK
        && address && release_in(address, out);
    curl_easy_cleanup(web);
    return ok;
}

static double asked_at;

static void *look_once(void *unused) {
    (void)unused;
    ReleaseNumber found;
    bool ok = ask_release(&found);
    pthread_mutex_lock(&lock);
    if (ok) newest = found;
    else asked_at = now_ms() - (DAY_S - RETRY_LATER_S) * 1000.0;
    pthread_mutex_unlock(&lock);
    return NULL;
}

void widget_release(ReleaseNumber *out) {
    pthread_mutex_lock(&lock);
    *out = newest;
    bool due = asked_at == 0.0 || now_ms() - asked_at > DAY_S * 1000.0;
    if (due) asked_at = now_ms();
    pthread_mutex_unlock(&lock);
    pthread_t thread;
    if (due && !pthread_create(&thread, NULL, look_once, NULL)) pthread_detach(thread);
}

int widget_arriving(void) { return 0; }

/* There is no installer to run here: the page has the programs and the steps. */
void widget_install_release(void) {
    pid_t child;
    char *line[] = { "setsid", "-f", "xdg-open", LATEST, NULL };
    if (!posix_spawnp(&child, line[0], NULL, NULL, line, environ)) waitpid(child, NULL, 0);
}
