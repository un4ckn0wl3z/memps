#include "app.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Lines go to stdout (the loader sends it back to whoever sent the payload), a
 * file, and a ring the page can show. Never log keys or link tokens. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char   ring[48 * 1024];
static size_t used;
static FILE  *file;

void log_open(const char *path) {
    pthread_mutex_lock(&lock);
    char old[256];
    snprintf(old, sizeof old, "%s.old", path); /* the one before may say why it ended */
    rename(path, old);
    file = fopen(path, "w");
    pthread_mutex_unlock(&lock);
}

void app_log(const char *fmt, ...) {
    char line[1024];
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    int n = (int)strftime(line, sizeof line, "%H:%M:%SZ ", &tm);
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    n = (int)strlen(line);
    line[n++] = '\n';
    line[n] = 0;

    pthread_mutex_lock(&lock);
    fputs(line, stdout);
    fflush(stdout);
    if (file) {
        fputs(line, file);
        fflush(file);
    }
    if (used + (size_t)n > sizeof ring) { /* drop the older half */
        size_t cut = used / 2;
        while (cut < used && ring[cut - 1] != '\n') cut++;
        memmove(ring, ring + cut, used - cut);
        used -= cut;
    }
    memcpy(ring + used, line, (size_t)n);
    used += (size_t)n;
    pthread_mutex_unlock(&lock);
}

size_t log_tail(char *out, size_t cap) {
    pthread_mutex_lock(&lock);
    size_t n = used < cap ? used : cap;
    memcpy(out, ring + used - n, n);
    pthread_mutex_unlock(&lock);
    return n;
}
