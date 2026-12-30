/* What may be touched.
 *
 * Only data: areas that can be read and written and hold no code. Firmware 14 keeps the
 * code of PS5 games where nothing can read it, and there is nothing to find there anyway. */
#include "app.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Firmware 14 puts a page of the system's own code here in every process. */
#define SYSTEM_PAGE     0x800000000ull
#define SYSTEM_PAGE_END 0x800004000ull

int mem_system_page(uint64_t start, uint64_t end) { return start < SYSTEM_PAGE_END && end > SYSTEM_PAGE; }

static int data_area(const map_t *m, int write) {
    return (m->prot & (MAP_R | MAP_X)) == MAP_R && (m->prot & MAP_W || !write) && m->end > m->start &&
           !mem_system_page(m->start, m->end);
}

static map_t *data_of(int pid, int write, int *n) {
    int all = 0, k = 0;
    map_t *m = sys_maps(pid, &all);
    if (!m) return NULL;
    for (int i = 0; i < all; i++) {
        if (!data_area(&m[i], write)) continue;
        if (k && m[k - 1].end == m[i].start) m[k - 1].end = m[i].end;
        else m[k++] = m[i];
    }
    *n = k;
    return m;
}
map_t *mem_data(int pid, int *n) { return data_of(pid, 1, n); }

int mem_ok(int pid, uint64_t addr, size_t len, int write) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static struct { map_t *maps; int count, of; int64_t when; } two[2];
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!len || addr + len < addr) return 0;
    pthread_mutex_lock(&lock);
    int64_t ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
    int w = !!write, ok = 0, anew = !two[w].maps || two[w].of != pid || ms - two[w].when >= 2000;
again:
    if (anew) {
        free(two[w].maps);
        two[w].count = 0;
        two[w].maps = data_of(pid, w, &two[w].count);
        two[w].of = pid;
        two[w].when = ms;
    }
    const map_t *maps = two[w].maps;
    for (int lo = 0, hi = maps ? two[w].count - 1 : -1; lo <= hi;) {
        int mid = (lo + hi) / 2;
        if (addr < maps[mid].start) hi = mid - 1;
        else if (addr >= maps[mid].end) lo = mid + 1;
        else { ok = addr + len <= maps[mid].end; break; }
    }
    if (!ok && !anew && ms - two[w].when >= 400) { anew = 1; goto again; } /* perhaps the game got more memory just now */
    pthread_mutex_unlock(&lock);
    return ok;
}

int mem_marked(int pid, uint64_t *base, uint64_t *size) {
    static const char want[] = "memps:image";    /* the target has a 0x01 in front of it, this copy doesn't */
    struct { char mark[16]; uint64_t start, end; } h;
    int n = 0;
    map_t *m = mem_data(pid, &n);
    uint8_t *b = malloc(1 << 20), ok[(1 << 20) / 4096 + 1];
    int rc = -1;
    for (int i = 0; m && b && rc && i < n; i++)
        for (uint64_t a = m[i].start; a < m[i].end && rc; a += 1 << 20) {
            size_t len = m[i].end - a < 1 << 20 ? (size_t)(m[i].end - a) : 1 << 20;
            if (!mem_read(pid, a, b, len, ok)) continue;
            for (size_t k = 0; k + sizeof h <= len; k += 16) {
                if (b[k] != 1 || memcmp(b + k + 1, want, sizeof want)) continue;
                memcpy(&h, b + k, sizeof h);
                if (h.start >= h.end || a + k < h.start || a + k >= h.end) continue;
                *base = h.start;
                *size = h.end - h.start;
                rc = 0;
                break;
            }
        }
    free(b);
    free(m);
    return rc;
}

size_t mem_read(int pid, uint64_t addr, uint8_t *buf, size_t len, uint8_t *ok) {
    size_t at = 0, good = 0, pages = (len + SYS_PAGE - 1) / SYS_PAGE;
    memset(ok, 0, pages);
    while (at < len) {
        size_t got = sys_read(pid, addr + at, buf + at, len - at);
        size_t end = at + got == len ? len : (at + got) / SYS_PAGE * SYS_PAGE;
        for (; at < end; at += SYS_PAGE) { ok[at / SYS_PAGE] = 1; good++; }
        if (at >= len) break;
        /* This page isn't there: go on behind it. */
        size_t skip = SYS_PAGE < len - at ? SYS_PAGE : len - at;
        memset(buf + at, 0, skip);
        at += skip;
    }
    return good;
}

/* Can the game's own code be read? The kernel decides that when the game starts. Only the system's
 * debug call is used to try it: for locked code that answers with an error, while going there by
 * physical memory would turn the console off. A few places are tried, one byte each. */
int mem_code(int pid) {
    int nmods = 0, all = 0, tried = 0, got = 0, areas = 0, prot = 0;
    mod_t *mods = mod_list(pid, &nmods);
    map_t *m = sys_maps(pid, &all);
    const mod_t *game = NULL;
    for (int i = 0; mods && i < nmods; i++) if (!strcmp(mods[i].name, "eboot.bin")) game = &mods[i];
    for (int i = 0; m && game && i < all && tried < 16; i++) {
        uint64_t a = m[i].start > game->base ? m[i].start : game->base, z = m[i].end < game->base + game->size ? m[i].end : game->base + game->size;
        if (!(m[i].prot & MAP_X) || a >= z || mem_system_page(a, z)) continue;
        areas++;
        prot |= m[i].prot;
        for (int k = 0; k < 4 && tried < 16; k++) {
            uint8_t b;
            tried++;
            got += sys_read(pid, a + (z - a) / 4 * (uint64_t)k, &b, 1) == 1;
        }
    }
    free(m);
    int r = !tried || !sys_alive(pid) ? CODE_UNKNOWN : got ? CODE_READABLE : CODE_LOCKED;
    if (r) app_log("code: %s, %d of %d places in %d areas could be read (%s%s%s), eboot.bin at %llx", r == CODE_READABLE ? "readable" : "locked", got, tried, areas,
                   prot & MAP_R ? "r" : "-", prot & MAP_W ? "w" : "-", prot & MAP_X ? "x" : "-", (unsigned long long)game->base);
    free(mods);
    return r;
}
