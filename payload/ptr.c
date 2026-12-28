/* Pointer paths.
 *
 * Where a value lies changes with each start of a game, but the game itself has to find it
 * too: from a static place, over one pointer or a few, each time plus a fixed
 * distance. Such a path stays good.
 *
 * It is looked for backwards. First: which pointers lead to the value, or to a place a little
 * before it (an object that the value is part of)? Then which lead to those, and so on. Each
 * step is one pass over all data, so nothing but the places of the last step is remembered. */
#include "app.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WIN    (1u << 20)
#define NODES  (1u << 16) /* places to go on from after each step */
#define MOST   (1u << 20) /* places seen in one step */
#define FOUND  4096
#define FILTER (1u << 24) /* bits */

typedef struct { uint64_t at; uint32_t parent; int32_t off; } node_t; /* the pointer at `at`, plus off, is the parent's place */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t   worker;
static int         started;
static atomic_int  busy, stop, step;
static atomic_ullong done, total;

typedef struct { int pid, pause; uint64_t addr; void (*then)(int id, path_t *p, int n, const char *err); int id; } job_t;

static int by_at(const void *a, const void *b) { uint64_t x = ((const node_t *)a)->at, y = ((const node_t *)b)->at; return (x > y) - (x < y); }
static int by_off(const void *a, const void *b) { int32_t x = ((const node_t *)a)->off, y = ((const node_t *)b)->off; return (x > y) - (x < y); }
static int far(const path_t *p) { int s = 0; for (int i = 0; i < p->n; i++) s += p->off[i]; return s; }
static int by_worth(const void *a, const void *b) { /* short ones over short distances first */
    const path_t *x = a, *y = b;
    if (x->n != y->n) return x->n - y->n;
    int p = far(x), q = far(y);
    if (p != q) return (p > q) - (p < q);
    int m = strcmp(x->mod, "eboot.bin") != 0, k = strcmp(y->mod, "eboot.bin") != 0;
    return m != k ? m - k : (x->base > y->base) - (x->base < y->base);
}

uint64_t ptr_walk(int pid, const path_t *p) {
    uint64_t a = mod_base(pid, p->mod);
    if (!a) return 0;
    a += p->base;
    for (int i = 0; i < p->n; i++) {
        uint64_t v;
        if (!mem_ok(pid, a, 8, 0) || sys_read(pid, a, &v, 8) != 8 || !v) return 0;
        a = v + (uint64_t)(int64_t)p->off[i];
    }
    return a;
}

/* One pass: every pointer to at most `reach` bytes before one of the n places in t (sorted). */
static const char *pass(const job_t *j, const map_t *m, int maps, const node_t *t, uint32_t n, int32_t reach, node_t *out, uint32_t *count, uint8_t *filter, uint8_t *buf, uint8_t *ok) {
    memset(filter, 0, FILTER / 8);
    for (uint32_t i = 0; i < n; i++)
        for (uint64_t g = (t[i].at - (uint64_t)reach) >> 12; g <= t[i].at >> 12; g++) filter[(g & (FILTER - 1)) >> 3] |= (uint8_t)(1 << (g & 7));
    uint64_t lo = t[0].at - (uint64_t)reach, span = t[n - 1].at - lo;
    *count = 0;
    for (int i = 0; i < maps; i++) {
        for (uint64_t a = m[i].start; a < m[i].end; a += WIN) {
            uint32_t len = m[i].end - a < WIN ? (uint32_t)(m[i].end - a) : WIN;
            if (atomic_load(&stop)) return "stopped";
            if (!mem_read(j->pid, a, buf, len, ok) && !sys_alive(j->pid)) return "the game is gone";
            atomic_fetch_add(&done, len);
            for (uint32_t k = 0; k + 8 <= len; k += 8) {
                uint64_t v;
                memcpy(&v, buf + k, 8);
                if (v - lo > span) continue; /* nearly all of them */
                uint64_t g = v >> 12;
                if (!(filter[(g & (FILTER - 1)) >> 3] >> (g & 7) & 1)) continue;
                uint32_t x = 0, y = n;
                while (x < y) { uint32_t mid = (x + y) / 2; if (t[mid].at < v) x = mid + 1; else y = mid; }
                for (int near = 0; x < n && near < 8 && t[x].at - v <= (uint64_t)reach; x++, near++) {
                    if (*count == MOST) return NULL; /* enough to choose from */
                    out[(*count)++] = (node_t){ a + k, x, (int32_t)(t[x].at - v) };
                }
            }
        }
    }
    return NULL;
}

static const char *search(const job_t *j, int32_t reach, path_t *found, int *nfound) {
    int maps = 0, nmods = 0;
    mod_t *mods = mod_list(j->pid, &nmods);
    const mod_t *in = mods ? mod_in(mods, nmods, j->addr) : NULL;
    if (in) { /* static: the value itself never moves */
        memset(found, 0, sizeof *found);
        memcpy(found[0].mod, in->name, sizeof in->name);
        found[0].base = j->addr - in->base;
        *nfound = 1;
        free(mods);
        return NULL;
    }
    /* The console's own libraries keep pointers to nearly everything, but not to any purpose. */
    int own = 0;
    for (int i = 0; i < nmods; i++) if (!mods[i].system) mods[own++] = mods[i];
    if (!own) { free(mods); return "the game's modules weren't found"; }
    map_t *m = mem_data(j->pid, &maps);
    node_t *level[PATH_MAX_STEPS + 1] = { 0 };
    uint32_t count[PATH_MAX_STEPS + 1] = { 1 };
    node_t *all = malloc(MOST * sizeof *all);
    uint8_t *filter = malloc(FILTER / 8), *buf = malloc(WIN), *ok = malloc(WIN / SYS_PAGE + 2);
    level[0] = malloc(sizeof(node_t));
    const char *bad = !m || !maps ? "nothing to read in this process" : !all || !filter || !buf || !ok || !level[0] ? "out of memory" : NULL;
    uint64_t sum = 0;
    for (int i = 0; m && i < maps; i++) sum += m[i].end - m[i].start;
    atomic_store(&total, sum);
    if (!bad) level[0][0] = (node_t){ j->addr, 0, 0 };
    *nfound = 0;
    for (int d = 1; !bad && d <= PATH_MAX_STEPS && count[d - 1] && *nfound < FOUND; d++) {
        atomic_store(&step, d);
        atomic_store(&done, 0);
        uint32_t n = 0, keep = 0;
        if ((bad = pass(j, m, maps, level[d - 1], count[d - 1], reach, all, &n, filter, buf, ok))) break;
        for (uint32_t i = 0; i < n; i++) {
            const mod_t *from = mod_in(mods, own, all[i].at);
            if (!from) { all[keep++] = all[i]; continue; }
            if (*nfound == FOUND) continue;
            /* It begins in a module: follow it to the value to write it down. */
            path_t *p = &found[(*nfound)++];
            memset(p, 0, sizeof *p);
            memcpy(p->mod, from->name, sizeof p->mod);
            p->base = all[i].at - from->base;
            const node_t *x = &all[i];
            for (int up = d; up >= 1; up--) { p->off[p->n++] = x->off; x = &level[up - 1][x->parent]; }
        }
        if (d == PATH_MAX_STEPS) break;
        if (keep > NODES) { qsort(all, keep, sizeof *all, by_off); keep = NODES; }
        qsort(all, keep, sizeof *all, by_at);
        if (!(level[d] = malloc((keep ? keep : 1) * sizeof(node_t)))) { bad = "out of memory"; break; }
        memcpy(level[d], all, keep * sizeof(node_t));
        count[d] = keep;
    }
    for (int d = 0; d <= PATH_MAX_STEPS; d++) free(level[d]);
    free(all); free(filter); free(buf); free(ok); free(m); free(mods);
    if (bad) return bad;
    /* The game went on meanwhile: only what still leads there counts. */
    int k = 0;
    for (int i = 0; i < *nfound; i++) if (ptr_walk(j->pid, &found[i]) == j->addr) found[k++] = found[i];
    qsort(found, (size_t)k, sizeof *found, by_worth);
    *nfound = k;
    return NULL;
}

static void *work(void *arg) {
    job_t *j = arg;
    path_t *p = calloc(FOUND, sizeof *p);
    int n = 0, paused = j->pause && sys_pause(j->pid, 1) == 0;
    const char *bad = p ? search(j, 0x800, p, &n) : "out of memory";
    if (!bad && !n) bad = search(j, 0x4000, p, &n); /* large objects */
    if (paused) sys_pause(j->pid, 0);
    if (!bad && !n) bad = "no way to this value was found that would still be good next time";
    app_log("pointers: %s, %d paths", bad ? bad : "done", n);
    j->then(j->id, p, n > PATHS ? PATHS : n, bad);
    free(p);
    free(j);
    atomic_store(&busy, 0);
    return NULL;
}

int ptr_start(int pid, uint64_t addr, int pause, int id, void (*then)(int, path_t *, int, const char *)) {
    pthread_mutex_lock(&lock);
    job_t *j = atomic_load(&busy) ? NULL : calloc(1, sizeof *j);
    int rc = -1;
    if (j) {
        if (started) { pthread_join(worker, NULL); started = 0; }
        *j = (job_t){ pid, pause, addr, then, id };
        atomic_store(&stop, 0);
        atomic_store(&step, 0);
        atomic_store(&done, 0);
        atomic_store(&total, 0);
        atomic_store(&busy, 1);
        if (pthread_create(&worker, NULL, work, j) == 0) { started = 1; rc = 0; }
        else { atomic_store(&busy, 0); free(j); }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

void ptr_stop(void) {
    pthread_mutex_lock(&lock);
    atomic_store(&stop, 1);
    if (started) { pthread_join(worker, NULL); started = 0; }
    pthread_mutex_unlock(&lock);
}

void ptr_cancel(void) { atomic_store(&stop, 1); }

size_t ptr_state(char *out, size_t cap) {
    return (size_t)snprintf(out, cap, "{\"busy\":%s,\"step\":%d,\"steps\":%d,\"done\":%llu,\"total\":%llu}", atomic_load(&busy) ? "true" : "false", atomic_load(&step), PATH_MAX_STEPS, atomic_load(&done), atomic_load(&total));
}
