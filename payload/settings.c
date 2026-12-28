/* What the user chose for memps itself, one "key=value" on each line. */
#include "app.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const way_t WRITE_WAYS[W_COUNT] = {
    { "auto",   "Automatic", "mdbg before firmware 8.40, DMAP from then on." },
    { "dmap",   "DMAP, like ps5debug-NG", "Puts the value into physical memory. The game keeps running. memps checks each address first, but a mistake here could turn the console off." },
    { "ptrace", "Debugger (ptrace), like etaHEN", "Attaches to the game, writes, and lets it go. The game stops for a moment each time, and a real one may then no longer load from the disk until it is started anew." },
    { "mdbg",   "mdbg", "The system's own debug call. The simplest one, but the system refuses it from firmware 8.40 on." },
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int        way = W_AUTO;
static atomic_int depth = 5, reach = 0x800;

int settings_depth(void) { return atomic_load(&depth); }
int settings_reach(void) { return atomic_load(&reach); }

/* With the lock held. */
static int take(const char *key, const char *v) {
    int n = atoi(v);
    if (!strcmp(key, "write")) { for (int i = 0; i < W_COUNT; i++) if (!strcmp(v, WRITE_WAYS[i].id)) { way = i; return 0; } return -1; }
    if (!strcmp(key, "depth") && n >= 1 && n <= PATH_MAX_STEPS) { atomic_store(&depth, n); return 0; }
    if (!strcmp(key, "reach") && n >= 0x100 && n <= 0x4000) { atomic_store(&reach, n); return 0; }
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
        char *v = strchr(l, '=');
        if (v) { *v++ = 0; take(l, v); }
    }
    if (f) fclose(f);
    sys_write_way(way);
    app_log("settings: write=%s depth=%d reach=%d", WRITE_WAYS[way].id, depth, reach);
    pthread_mutex_unlock(&lock);
}

int settings_set(const char *key, const char *value) {
    char p[256], t[264];
    path(p, sizeof p);
    snprintf(t, sizeof t, "%s.new", p);
    pthread_mutex_lock(&lock);
    if (take(key, value) != 0) { pthread_mutex_unlock(&lock); return -1; }
    if (!strcmp(key, "write")) sys_write_way(way);
    app_log("setting: %s=%s", key, value);
    FILE *f = fopen(t, "w");
    int bad = !f || fprintf(f, "write=%s\ndepth=%d\nreach=%d\n", WRITE_WAYS[way].id, depth, reach) < 0;
    if (f && fclose(f) != 0) bad = 1;
    if (bad || rename(t, p) != 0) app_log("setting: could not be kept for next time");
    pthread_mutex_unlock(&lock);
    return 0;
}

int settings_json(char *out, size_t cap) {
    pthread_mutex_lock(&lock);
    size_t n = (size_t)snprintf(out, cap, "{\"write\":\"%s\",\"auto\":\"%s\",\"depth\":%d,\"reach\":%d,\"ways\":[", WRITE_WAYS[way].id, WRITE_WAYS[sys_write_auto()].id, depth, reach);
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < W_COUNT && n < cap; i++)
        n += (size_t)snprintf(out + n, cap - n, "%s{\"id\":\"%s\",\"name\":\"%s\",\"about\":\"%s\"}", i ? "," : "", WRITE_WAYS[i].id, WRITE_WAYS[i].name, WRITE_WAYS[i].about);
    if (n < cap) n += (size_t)snprintf(out + n, cap - n, "]}");
    return n < cap ? (int)n : -1;
}
