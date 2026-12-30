#include "release.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH_ROOM 4096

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

static bool exec_line(char *out, size_t room) {
    char exe[PATH_ROOM];
    if (!own_program(exe, sizeof exe) || room < 4 * strlen(exe) + 16) return false;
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
