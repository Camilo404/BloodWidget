#ifndef WIDGET_CLIENTS_H
#define WIDGET_CLIENTS_H
#include <stdbool.h>
#include <stddef.h>

#define MOST_ENGINES 8

typedef struct { char name[16]; unsigned long long busy, all; unsigned int count; } Engine;
typedef struct { unsigned long long id, bytes; Engine engines[MOST_ENGINES]; int engine_count; } Client;
typedef struct { Client *items; size_t count, room; double at; } Clients;

bool client_in(const char *text, const char *card, Client *out);
bool clients_of(const char *proc, const char *card, Clients *out);
float use_between(Clients *last, const Clients *now);
bool clients_read(const char *card, float *use, float *used_gb);

#endif
