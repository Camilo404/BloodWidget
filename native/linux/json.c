#include "json.h"
#include <stdlib.h>
#include <string.h>

static const char *after_text(const char *at) {
    for (at++; *at && *at != '"'; at++) if (*at == '\\' && at[1]) at++;
    return *at ? at + 1 : at;
}

static const char *after_value(const char *at) {
    int depth = 0;
    while (*at) {
        if (*at == '"') {
            at = after_text(at);
            if (!depth) return at;
            continue;
        }
        if (!depth && (*at == ',' || *at == '}' || *at == ']')) return at;
        if (*at == '{' || *at == '[') depth++;
        if ((*at == '}' || *at == ']') && !--depth) return at + 1;
        at++;
    }
    return at;
}

static const char *skip_space(const char *at) { return at + strspn(at, " \t\r\n:,"); }

const char *value_of(const char *object, const char *key) {
    size_t len = strlen(key);
    if (!object || *object != '{') return NULL;
    for (const char *at = skip_space(object + 1); *at == '"';) {
        const char *end = after_text(at), *value = skip_space(end);
        if ((size_t)(end - at) == len + 2 && !strncmp(at + 1, key, len)) return value;
        at = skip_space(after_value(value));
    }
    return NULL;
}

double number_of(const char *object, const char *key) {
    const char *value = value_of(object, key);
    return value ? strtod(value, NULL) : 0.0;
}

bool truth_of(const char *object, const char *key) {
    const char *value = value_of(object, key);
    return value && !strncmp(value, "true", 4);
}

const char *first_in(const char *list) {
    if (!list || *(list = skip_space(list)) != '[') return NULL;
    list = skip_space(list + 1);
    return *list == '{' ? list : NULL;
}

const char *next_in(const char *object) {
    object = skip_space(after_value(object));
    return *object == '{' ? object : NULL;
}

bool text_of(const char *object, const char *key, char *out, size_t room) {
    const char *value = value_of(object, key);
    if (!value || *value != '"') return false;
    size_t len = strcspn(++value, "\"\\");
    if (value[len] != '"' || len >= room) return false;
    memcpy(out, value, len);
    out[len] = 0;
    return true;
}
