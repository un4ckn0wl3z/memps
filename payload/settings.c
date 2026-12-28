/* What the user chose for memps itself, one "key=value" on each line. */
#include "app.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

const way_t WRITE_WAYS[W_COUNT] = {
    { "auto",   "Automatic", "mdbg before firmware 8.40, DMAP from then on." },
    { "dmap",   "DMAP, like ps5debug-NG", "Puts the value into physical memory. The game keeps running. memps checks each address first, but a mistake here could turn the console off." },
    { "ptrace", "Debugger (ptrace), like etaHEN", "Attaches to the game, writes, and lets it go. The game stops for a moment each time, and some games don't take that well." },
    { "mdbg",   "mdbg", "The system's own debug call. The simplest one, but the system refuses it from firmware 8.40 on." },
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int way = W_AUTO;

static int way_of(const char *id) {
    for (int i = 0; i < W_COUNT; i++) if (!strcmp(id, WRITE_WAYS[i].id)) return i;
    return -1;
}

static void path(char *out, size_t cap) { snprintf(out, cap, "%s/settings.txt", SYS_DATA_DIR); }

void settings_load(void) {
    char p[256], l[128];
    path(p, sizeof p);
    FILE *f = fopen(p, "r");
    pthread_mutex_lock(&lock);
    while (f && fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        int w = !strncmp(l, "write=", 6) ? way_of(l + 6) : -1;
        if (w >= 0) way = w;
    }
    if (f) fclose(f);
    sys_write_way(way);
    app_log("setting: write=%s", WRITE_WAYS[way].id);
    pthread_mutex_unlock(&lock);
}

int settings_set(const char *key, const char *value) {
    int w = !strcmp(key, "write") ? way_of(value) : -1;
    if (w < 0) return -1;
    char p[256], t[264];
    path(p, sizeof p);
    snprintf(t, sizeof t, "%s.new", p);
    pthread_mutex_lock(&lock);
    way = w;
    sys_write_way(way);
    app_log("setting: write=%s", WRITE_WAYS[way].id);
    FILE *f = fopen(t, "w");
    int bad = !f || fprintf(f, "write=%s\n", WRITE_WAYS[way].id) < 0;
    if (f && fclose(f) != 0) bad = 1;
    if (bad || rename(t, p) != 0) app_log("setting: could not be kept for next time");
    pthread_mutex_unlock(&lock);
    return 0;
}

int settings_json(char *out, size_t cap) {
    pthread_mutex_lock(&lock);
    size_t n = (size_t)snprintf(out, cap, "{\"write\":\"%s\",\"auto\":\"%s\",\"ways\":[", WRITE_WAYS[way].id, WRITE_WAYS[sys_write_auto()].id);
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < W_COUNT && n < cap; i++)
        n += (size_t)snprintf(out + n, cap - n, "%s{\"id\":\"%s\",\"name\":\"%s\",\"about\":\"%s\"}", i ? "," : "", WRITE_WAYS[i].id, WRITE_WAYS[i].name, WRITE_WAYS[i].about);
    if (n < cap) n += (size_t)snprintf(out + n, cap - n, "]}");
    return n < cap ? (int)n : -1;
}
