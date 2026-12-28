/* Pointer paths.
 *
 * Where a value lies changes with each start of a game, but the game itself has to find it
 * too: from a static place, over one pointer or a few, each time plus a fixed
 * distance. Such a path stays good.
 *
 * It is looked for backwards. First: which pointers lead to the value, or to a place a little
 * before it (an object that the value is part of)? Then which lead to those, and so on. Each
 * step is one pass over all data, so nothing but the places of the last step is remembered.
 *
 * In a real game this finds hundreds of thousands of ways, nearly all by chance, and the true one
 * need not be among the shortest. So they are all kept in a file, and each later start of the game
 * throws out those that lead elsewhere: Cheat Engine's "rescan". */
#include "app.h"
#include "refs.h"
#include "sig.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WIN    (1u << 20)
#define NODES  (1u << 18) /* places to go on from after each step */
#define MOST   (1u << 21) /* places seen in one step */
#define WAYS   400000 /* kept in all */
#define CACHE  1024   /* pages, while ways are followed */
#define FILTER (1u << 24) /* bits */

typedef struct { uint64_t at; uint32_t parent; int32_t off; } node_t; /* the pointer at `at`, plus off, is the parent's place */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t   worker;
static int         started;
static atomic_int  busy, stop, step, in_code;
static atomic_ullong done, total;

typedef struct { int pid, pause; uint64_t addr; char in[256], out[256]; void (*then)(int id, const ptr_done_t *r); int id; path_t *given; int ngiven; } job_t;

/* A path_t in less space, for large numbers of them. */
typedef struct { uint8_t mod, n; uint16_t seen; uint32_t base; int32_t off[PATH_MAX_STEPS]; } way_c;
typedef struct { char mod[256][40]; int mods, n; way_c *w; } pool_t;

static int by_at(const void *a, const void *b) { uint64_t x = ((const node_t *)a)->at, y = ((const node_t *)b)->at; return (x > y) - (x < y); }
static int by_off(const void *a, const void *b) { int32_t x = ((const node_t *)a)->off, y = ((const node_t *)b)->off; return (x > y) - (x < y); }
static int64_t far(const way_c *p) { int64_t s = 0; for (int i = 0; i < p->n; i++) s += p->off[i]; return s; }
static int by_worth(const void *a, const void *b) { /* short ones over short distances first; eboot.bin is mod 0 */
    const way_c *x = a, *y = b;
    int u = x->seen ? x->n + 2 - x->seen : 0, v = y->seen ? y->n + 2 - y->seen : 0; /* what the code lacks */
    if (u != v) return u - v;
    if (x->n != y->n) return x->n - y->n;
    int64_t p = far(x), q = far(y);
    if (p != q) return (p > q) - (p < q);
    if (!x->mod != !y->mod) return x->mod ? 1 : -1;
    return x->base != y->base ? (x->base > y->base) - (x->base < y->base) : memcmp(x->off, y->off, sizeof x->off);
}
static void unpack(const pool_t *p, const way_c *w, path_t *out) {
    memset(out, 0, sizeof *out);
    memcpy(out->mod, p->mod[w->mod], sizeof out->mod);
    out->base = w->base;
    out->n = w->n;
    out->seen = w->seen;
    memcpy(out->off, w->off, sizeof out->off);
}

/* ---------- the file ---------- */

typedef struct { char what[16]; uint32_t steps, mods, n, zero; } head_t;
#define WHAT "memps ways 1"

static int pool_write(const pool_t *p, const char *path) {
    head_t h = { WHAT, PATH_MAX_STEPS, (uint32_t)p->mods, (uint32_t)p->n, 0 };
    FILE *f = fopen(path, "wb");
    int bad = !f || fwrite(&h, sizeof h, 1, f) != 1 || fwrite(p->mod, 40, h.mods, f) != h.mods || fwrite(p->w, sizeof *p->w, h.n, f) != h.n;
    if (f && fclose(f) != 0) bad = 1;
    if (bad && f) unlink(path);
    return bad ? -1 : 0;
}

static int pool_read(pool_t *p, const char *path) {
    head_t h;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int bad = fread(&h, sizeof h, 1, f) != 1 || strncmp(h.what, WHAT, sizeof h.what) || h.steps != PATH_MAX_STEPS || !h.mods || h.mods > 256 || !h.n || h.n > WAYS
        || fread(p->mod, 40, h.mods, f) != h.mods || fread(p->w, sizeof *p->w, h.n, f) != h.n;
    fclose(f);
    if (bad) return -1;
    p->mods = (int)h.mods;
    p->n = (int)h.n;
    for (int i = 0; i < p->mods; i++) p->mod[i][39] = 0;
    for (int i = 0; i < p->n; i++) if (p->w[i].mod >= p->mods || p->w[i].n > PATH_MAX_STEPS) return -1;
    return 0;
}

/* ---------- following ---------- */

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

/* Keeps the ways that lead to addr now. Many share their first pointers, so pages are kept. */
static const char *pool_check(const job_t *j, pool_t *p, uint64_t addr) {
    uint64_t *page = calloc(CACHE, sizeof *page), base[256];
    uint8_t *data = malloc(CACHE * SYS_PAGE);
    int k = 0;
    const char *bad = page && data ? NULL : "out of memory";
    for (int i = 0; i < p->mods; i++) base[i] = mod_base(j->pid, p->mod[i]);
    atomic_store(&done, 0);
    atomic_store(&total, (unsigned long long)p->n);
    for (int i = 0; i < p->n && !bad; i++) {
        const way_c *w = &p->w[i];
        uint64_t a = base[w->mod] ? base[w->mod] + w->base : 0;
        for (int d = 0; d < w->n && a; d++) {
            uint64_t v = 0, at = a & ~(uint64_t)(SYS_PAGE - 1), in = a - at;
            size_t slot = (size_t)(a / SYS_PAGE * 0x9e3779b97f4a7c15ull >> 54) % CACHE;
            if (!mem_ok(j->pid, a, 8, 0)) v = 0;
            else if (in > SYS_PAGE - 8) { if (sys_read(j->pid, a, &v, 8) != 8) v = 0; }
            else {
                if (page[slot] != at) page[slot] = sys_read(j->pid, at, data + slot * SYS_PAGE, SYS_PAGE) == SYS_PAGE ? at : 0;
                if (page[slot] == at) memcpy(&v, data + slot * SYS_PAGE + in, 8);
            }
            a = v ? v + (uint64_t)(int64_t)w->off[d] : 0;
        }
        if (a == addr) p->w[k++] = *w;
        if (!(i & 1023)) { atomic_store(&done, (unsigned long long)i); if (atomic_load(&stop)) bad = "stopped"; else if (!sys_alive(j->pid)) bad = "the game is gone"; }
    }
    free(page);
    free(data);
    if (!bad) p->n = k;
    return bad;
}

/* Which of the ways does the game's code take? Where the code can't be read, this stays unknown. */
static refs_t *score(const job_t *j, pool_t *p, uint64_t *base) {
    if (!p->n || !code_readable(j->pid)) return NULL;
    refs_t *r = refs_new(p->n);
    refs_way w;
    atomic_store(&in_code, 1);
    for (int i = 0; i < p->mods; i++) base[i] = mod_base(j->pid, p->mod[i]);
#define WAY(i) (w.start = base[p->w[i].mod] ? base[p->w[i].mod] + p->w[i].base : 0, w.n = p->w[i].n, memcpy(w.off, p->w[i].off, sizeof w.off), &w)
    for (int i = 0; r && i < p->n; i++) refs_want(r, WAY(i));
    const char *bad = r ? refs_look(r, j->pid, &stop, &done, &total) : "out of memory";
    if (bad) { app_log("pointers: the code wasn't looked at (%s)", bad); refs_free(r); r = NULL; }
    int full = 0;
    for (int i = 0; r && i < p->n; i++) { p->w[i].seen = (uint16_t)(1 + refs_seen(r, WAY(i))); full += p->w[i].seen == p->w[i].n + 2; }
#undef WAY
    if (r) app_log("pointers: %d of %d ways are in the code from end to end", full, p->n);
    return r;
}

/* ---------- searching ---------- */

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
                    if (*count == MOST) { /* too many: only shorter distances from here on */
                        uint32_t c = 0;
                        reach /= 2;
                        for (uint32_t q = 0; q < MOST; q++) if (out[q].off <= reach) out[c++] = out[q];
                        *count = c;
                        if (c == MOST) return NULL;
                        if (t[x].at - v > (uint64_t)reach) break;
                    }
                    out[(*count)++] = (node_t){ a + k, x, (int32_t)(t[x].at - v) };
                }
            }
        }
    }
    return NULL;
}

static const char *search(const job_t *j, int depth, int32_t reach, pool_t *found) {
    int maps = 0, nmods = 0;
    mod_t *mods = mod_list(j->pid, &nmods);
    const mod_t *in = mods ? mod_in(mods, nmods, j->addr) : NULL;
    found->n = 0;
    if (in) { /* static: the value itself never moves */
        memcpy(found->mod[0], in->name, sizeof in->name);
        found->mods = found->n = 1;
        found->w[0] = (way_c){ .base = (uint32_t)(j->addr - in->base) };
        free(mods);
        return NULL;
    }
    /* The console's own libraries keep pointers to nearly everything, but not to any purpose. */
    int own = 0;
    for (int i = 0; i < nmods; i++) if (!mods[i].system && own < 256) mods[own++] = mods[i];
    if (!own) { free(mods); return "the game's modules weren't found"; }
    uint8_t name[256]; /* eboot.bin first */
    found->mods = 1;
    strcpy(found->mod[0], "eboot.bin");
    for (int i = 0; i < own; i++) {
        name[i] = 0;
        if (!strcmp(mods[i].name, "eboot.bin")) continue;
        if (found->mods == 256) { own = i; break; }
        name[i] = (uint8_t)found->mods;
        memcpy(found->mod[found->mods++], mods[i].name, 40);
    }
    map_t *m = mem_data(j->pid, &maps), *ms = calloc((size_t)(maps + own) + 1, sizeof *ms);
    int statics = 0; /* the parts of m that lie in modules, for the last step */
    for (int i = 0; m && ms && i < maps; i++)
        for (int k = 0; k < own; k++) {
            uint64_t a = m[i].start > mods[k].base ? m[i].start : mods[k].base, z = mods[k].base + mods[k].size;
            if (z > m[i].end) z = m[i].end;
            a = (a + 7) & ~7ull;
            if (a < z && statics < maps + own) ms[statics++] = (map_t){ a, z, m[i].prot };
        }
    node_t *level[PATH_MAX_STEPS + 1] = { 0 };
    uint32_t count[PATH_MAX_STEPS + 1] = { 1 };
    node_t *all = malloc(MOST * sizeof *all);
    uint8_t *filter = malloc(FILTER / 8), *buf = malloc(WIN), *ok = malloc(WIN / SYS_PAGE + 2);
    level[0] = malloc(sizeof(node_t));
    const char *bad = !m || !maps ? "nothing to read in this process" : !all || !filter || !buf || !ok || !level[0] || !ms ? "out of memory" : NULL;
    if (!bad) level[0][0] = (node_t){ j->addr, 0, 0 };
    for (int d = 1; !bad && d <= depth && count[d - 1]; d++) {
        const map_t *mm = d == depth ? ms : m;
        int k = d == depth ? statics : maps;
        uint64_t sum = 0;
        for (int i = 0; i < k; i++) sum += mm[i].end - mm[i].start;
        atomic_store(&done, 0);
        atomic_store(&total, sum);
        atomic_store(&step, d);
        uint32_t n = 0, keep = 0;
        if ((bad = pass(j, mm, k, level[d - 1], count[d - 1], reach, all, &n, filter, buf, ok))) break;
        /* Those in a module are where a way begins; they go to the end. */
        for (uint32_t i = 0; i < n; i++) if (!mod_in(mods, own, all[i].at)) { node_t t = all[keep]; all[keep++] = all[i]; all[i] = t; }
        uint32_t begins = n - keep, room = (uint32_t)(WAYS - found->n) / (uint32_t)(depth - d + 1);
        if (begins > room) { qsort(all + keep, begins, sizeof *all, by_off); begins = room; }
        for (uint32_t i = keep; i < keep + begins; i++) {
            const mod_t *from = mod_in(mods, own, all[i].at);
            uint64_t base = all[i].at - from->base;
            if (base > UINT32_MAX) continue;
            way_c *w = &found->w[found->n++];
            *w = (way_c){ .mod = name[from - mods], .base = (uint32_t)base };
            const node_t *x = &all[i];
            for (int up = d; up >= 1; up--) { w->off[w->n++] = x->off; x = &level[up - 1][x->parent]; }
        }
        app_log("pointers: step %d, %u places, %u ways", d, keep, n - keep);
        if (d == depth) break;
        if (keep > NODES) { qsort(all, keep, sizeof *all, by_off); keep = NODES; }
        qsort(all, keep, sizeof *all, by_at);
        if (!(level[d] = malloc((keep ? keep : 1) * sizeof(node_t)))) { bad = "out of memory"; break; }
        memcpy(level[d], all, keep * sizeof(node_t));
        count[d] = keep;
    }
    for (int d = 0; d <= PATH_MAX_STEPS; d++) free(level[d]);
    free(all); free(filter); free(buf); free(ok); free(m); free(ms); free(mods);
    /* The game went on meanwhile: only what still leads there counts. */
    return bad ? bad : pool_check(j, found, j->addr);
}

static void *work(void *arg) {
    job_t *j = arg;
    pool_t *p = calloc(1, sizeof *p);
    path_t *best = calloc(PATHS, sizeof *best);
    ptr_done_t r = { 0 };
    if (p) p->w = malloc(WAYS * sizeof *p->w);
    if (!p || !p->w || !best) r.err = "out of memory";
    r.full = -1;
    for (int i = 0; !r.err && i < j->ngiven; i++) {
        const path_t *g = &j->given[i];
        int m = 0;
        if (!p->mods) { strcpy(p->mod[0], "eboot.bin"); p->mods = 1; }
        while (m < p->mods && strcmp(p->mod[m], g->mod)) m++;
        if (m == 256 || g->base > UINT32_MAX) continue;
        if (m == p->mods) memcpy(p->mod[p->mods++], g->mod, 40);
        way_c *w = &p->w[p->n++];
        *w = (way_c){ .mod = (uint8_t)m, .n = (uint8_t)g->n, .base = (uint32_t)g->base };
        memcpy(w->off, g->off, sizeof w->off);
    }
    int paused = j->pause && sys_pause(j->pid, 1) == 0;
    if (!r.err && *j->in) {
        if (pool_read(p, j->in) == 0) { r.before = p->n; r.err = pool_check(j, p, j->addr); }
        else { p->n = 0; app_log("pointers: %s can't be read", j->in); }
        if (r.before && !r.err) app_log("pointers: %d of %d ways are left", p->n, r.before);
    }
    if (!r.err && !p->n && !j->ngiven) {
        int depth = settings_depth(), reach = settings_reach();
        r.before = 0;
        r.err = search(j, depth, reach, p);
        if (!r.err && !p->n && reach < 0x4000) r.err = search(j, depth, 0x4000, p); /* large objects */
        if (!r.err && !p->n) r.err = "no way to this value was found that would still be good next time. More pointers in a row or larger distances (Settings) may help";
        app_log("pointers: %s, %d ways", r.err ? r.err : "done", p->n);
    }
    if (paused) sys_pause(j->pid, 0);
    uint64_t base[256];
    refs_t *refs = r.err ? NULL : score(j, p, base);
    if (atomic_load(&stop) && !r.err) r.err = "stopped";
    if (!r.err) {
        qsort(p->w, (size_t)p->n, sizeof *p->w, by_worth);
        if (p->n > PATHS && pool_write(p, j->out) != 0) { app_log("pointers: %s can't be written, only the best are kept", j->out); p->n = PATHS; }
        r.p = best;
        r.all = p->n;
        r.n = p->n > PATHS ? PATHS : p->n;
        for (int i = 0; i < r.n; i++) unpack(p, &p->w[i], &best[i]);
        if (refs) {
            uint64_t place[PATHS];
            int k = 0;
            r.full = 0;
            for (int i = 0; i < r.n; i++) {
                r.full += best[i].seen == best[i].n + 2;
                uint64_t a = base[p->w[i].mod] + p->w[i].base;
                int q = 0;
                while (q < k && place[q] != a) q++;
                if (q == k) place[k++] = a;
            }
            sig_make(j->pid, table_version(), place, k, refs, &stop, &done, &total);
        }
    }
    refs_free(refs);
    atomic_store(&in_code, 0);
    j->then(j->id, &r);
    if (p) free(p->w);
    free(p);
    free(best);
    free(j->given);
    free(j);
    atomic_store(&busy, 0);
    return NULL;
}

static int launch(void *(*fn)(void *), void *arg) {
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (!atomic_exchange(&busy, 1)) {
        if (started) { pthread_join(worker, NULL); started = 0; }
        atomic_store(&stop, 0);
        atomic_store(&step, 0);
        atomic_store(&in_code, 0);
        atomic_store(&done, 0);
        atomic_store(&total, 0);
        if (pthread_create(&worker, NULL, fn, arg) == 0) { started = 1; rc = 0; } else atomic_store(&busy, 0);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int ptr_start(int pid, uint64_t addr, int pause, const char *in, const char *out, int id, void (*then)(int, const ptr_done_t *)) {
    job_t *j = calloc(1, sizeof *j);
    if (!j) return -1;
    *j = (job_t){ .pid = pid, .pause = pause, .addr = addr, .then = then, .id = id };
    snprintf(j->in, sizeof j->in, "%s", in ? in : "");
    snprintf(j->out, sizeof j->out, "%s", out);
    if (launch(work, j) == 0) return 0;
    free(j);
    return -1;
}

int ptr_check(int pid, uint64_t addr, const path_t *p, int n, int id, void (*then)(int, const ptr_done_t *)) {
    job_t *j = calloc(1, sizeof *j);
    path_t *g = malloc((size_t)n * sizeof *g + 1);
    if (j && g) {
        memcpy(g, p, (size_t)n * sizeof *g);
        *j = (job_t){ .pid = pid, .addr = addr, .then = then, .id = id, .given = g, .ngiven = n };
        if (n > 0 && launch(work, j) == 0) return 0;
    }
    free(g);
    free(j);
    return -1;
}

typedef struct { void (*fn)(void *, atomic_int *, atomic_ullong *, atomic_ullong *); void *arg; } run_t;
static void *run(void *arg) {
    run_t r = *(run_t *)arg;
    free(arg);
    atomic_store(&in_code, 1);
    r.fn(r.arg, &stop, &done, &total);
    atomic_store(&in_code, 0);
    atomic_store(&busy, 0);
    return NULL;
}
int ptr_run(void (*fn)(void *, atomic_int *, atomic_ullong *, atomic_ullong *), void *arg) {
    run_t *r = malloc(sizeof *r);
    if (!r) return -1;
    *r = (run_t){ fn, arg };
    if (launch(run, r) == 0) return 0;
    free(r);
    return -1;
}

void ptr_stop(void) {
    pthread_mutex_lock(&lock);
    atomic_store(&stop, 1);
    if (started) { pthread_join(worker, NULL); started = 0; }
    pthread_mutex_unlock(&lock);
}

void ptr_cancel(void) { atomic_store(&stop, 1); }

size_t ptr_state(char *out, size_t cap) {
    return (size_t)snprintf(out, cap, "{\"busy\":%s,\"code\":%s,\"step\":%d,\"steps\":%d,\"done\":%llu,\"total\":%llu}", atomic_load(&busy) ? "true" : "false", atomic_load(&in_code) ? "true" : "false", atomic_load(&step), settings_depth(), atomic_load(&done), atomic_load(&total));
}
