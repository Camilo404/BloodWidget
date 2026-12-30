#ifndef WIDGET_JSON_H
#define WIDGET_JSON_H
#include <stdbool.h>
#include <stddef.h>

const char *value_of(const char *object, const char *key);
double number_of(const char *object, const char *key);
bool truth_of(const char *object, const char *key);
bool text_of(const char *object, const char *key, char *out, size_t room);
const char *first_in(const char *list);
const char *next_in(const char *object);

#endif
