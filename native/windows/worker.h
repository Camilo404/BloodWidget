#ifndef WIDGET_WORKER_H
#define WIDGET_WORKER_H
#include <windows.h>

static inline void start_worker(HANDLE *wake, BOOL awake, LPTHREAD_START_ROUTINE run) {
    if (*wake) return;
    *wake = CreateEventW(NULL, FALSE, awake, NULL);
    HANDLE thread = *wake ? CreateThread(NULL, 0, run, NULL, 0, NULL) : NULL;
    if (thread) CloseHandle(thread);
}

#endif
