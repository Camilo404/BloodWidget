#include <fontconfig/fontconfig.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>

static const unsigned char ANTON[] = {
#embed "fonts/Anton-Regular.ttf"
};

static FcPattern *match(const char *family, int weight) {
    FcResult result;
    FcPattern *wanted = FcPatternBuild(NULL, FC_FAMILY, FcTypeString, family, FC_WEIGHT, FcTypeInteger, weight, NULL);
    FcConfigSubstitute(NULL, wanted, FcMatchPattern);
    FcDefaultSubstitute(wanted);
    FcPattern *found = FcFontMatch(NULL, wanted, &result);
    FcPatternDestroy(wanted);
    return found;
}

static bool installed(const char *family) {
    FcChar8 *name;
    bool found = false;
    FcPattern *best = match(family, FC_WEIGHT_REGULAR);
    for (int i = 0; best && !found && FcPatternGetString(best, FC_FAMILY, i, &name) == FcResultMatch; i++) found = !strcasecmp((const char *)name, family);
    if (best) FcPatternDestroy(best);
    return found;
}

static bool lend_name(const char *path, const char *family) {
    FcFontSet *own = FcConfigGetFonts(NULL, FcSetApplication);
    int before = own ? own->nfont : 0;
    if (!FcConfigAppFontAddFile(NULL, (const FcChar8 *)path)) return false;
    own = FcConfigGetFonts(NULL, FcSetApplication);
    for (int i = before; own && i < own->nfont; i++) {
        FcPatternDel(own->fonts[i], FC_FAMILY);
        FcPatternAddString(own->fonts[i], FC_FAMILY, (const FcChar8 *)family);
    }
    return true;
}

/* The widget asks for two fonts of Windows. Without them others take their names, only in this program. */
__attribute__((constructor)) static void add_faces(void) {
    char path[64];
    FcChar8 *mono;
    if (!FcInit()) return;
    int file = installed("Impact") ? -1 : memfd_create("Anton", MFD_CLOEXEC);
    if (file >= 0) {
        snprintf(path, sizeof path, "/proc/self/fd/%d", file);
        if (write(file, ANTON, sizeof ANTON) != (ssize_t)sizeof ANTON || !lend_name(path, "Impact")) close(file);
    }
    if (installed("Cascadia Mono")) return;
    FcPattern *best = match("monospace", FC_WEIGHT_SEMIBOLD);
    if (best && FcPatternGetString(best, FC_FILE, 0, &mono) == FcResultMatch) lend_name((const char *)mono, "Cascadia Mono");
    if (best) FcPatternDestroy(best);
}
