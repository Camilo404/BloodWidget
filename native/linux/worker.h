#ifndef WIDGET_WORKER_H
#define WIDGET_WORKER_H
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

static inline bool start_worker(void *(*run)(void *)) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, run, NULL)) return false;
    pthread_detach(thread);
    return true;
}

#endif
