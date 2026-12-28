/* Modules: the game's eboot.bin and the libraries (.prx, .sprx) it has loaded. Places inside
 * them are static: base + offset stays the same from one start to the next, only the base moves.
 * Written the way people know it from the PC: eboot.bin+1A2B30, [[eboot.bin+1A2B30]+18]+4C */
#include "app.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static mod_t *mods;       /* sorted by address */
static int    count, of;
static struct timespec when;

static int by_base(const void *a, const void *b) { uint64_t x = ((const mod_t *)a)->base, y = ((const mod_t *)b)->base; return (x > y) - (x < y); }

/* With the lock held. Games load libraries late, so the list isn't kept for long. */
static void look(int pid) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (mods && of == pid && now.tv_sec - when.tv_sec < 3) return;
    free(mods);
    count = 0;
    mods = sys_mods(pid, &count);
    of = pid;
    when = now;
    if (!mods) return;
    for (int i = 0; i < count; i++) for (char *c = mods[i].name; *c; c++) if (!isalnum((unsigned char)*c) && !strchr("._-", *c)) *c = '_';
    qsort(mods, (size_t)count, sizeof *mods, by_base);
}

mod_t *mod_list(int pid, int *n) {
    pthread_mutex_lock(&lock);
    look(pid);
    mod_t *out = malloc(((size_t)count + 1) * sizeof *out);
    if (out && count) memcpy(out, mods, (size_t)count * sizeof *out);
    *n = out ? count : 0;
    pthread_mutex_unlock(&lock);
    return out;
}

const mod_t *mod_in(const mod_t *m, int n, uint64_t addr) {
    int x = 0, y = n;
    while (x < y) { int mid = (x + y) / 2; if (m[mid].base <= addr) x = mid + 1; else y = mid; }
    return x && addr - m[x - 1].base < m[x - 1].size ? &m[x - 1] : NULL;
}

uint64_t mod_base(int pid, const char *name) {
    uint64_t b = 0;
    pthread_mutex_lock(&lock);
    look(pid);
    for (int i = 0; i < count && !b; i++) if (!strcasecmp(mods[i].name, name)) b = mods[i].base;
    pthread_mutex_unlock(&lock);
    return b;
}

size_t mod_text(int pid, uint64_t addr, char *out, size_t cap) {
    pthread_mutex_lock(&lock);
    look(pid);
    const mod_t *m = mod_in(mods, mods ? count : 0, addr);
    size_t n = m ? (size_t)snprintf(out, cap, "%s+%llX", m->name, (unsigned long long)(addr - m->base)) : 0;
    pthread_mutex_unlock(&lock);
    if (!n) *out = 0;
    return n;
}

void path_text(const path_t *p, char *out, size_t cap) {
    size_t o = 0;
    for (int i = 0; i < p->n; i++) o += (size_t)snprintf(out + o, cap - o, "[");
    o += (size_t)snprintf(out + o, cap - o, "%s+%llX", p->mod, (unsigned long long)p->base);
    for (int i = 0; i < p->n; i++) o += (size_t)snprintf(out + o, cap - o, "]%c%X", p->off[i] < 0 ? '-' : '+', (unsigned)abs(p->off[i]));
}

static int hex(const char **s, uint64_t *v) {
    const char *p = *s;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    int n = 0;
    for (*v = 0; isxdigit((unsigned char)*p); p++, n++) { if (n == 16) return -1; *v = *v << 4 | (uint64_t)(isdigit((unsigned char)*p) ? *p - '0' : tolower((unsigned char)*p) - 'a' + 10); }
    *s = p;
    return n ? 0 : -1;
}

/* An address, module+offset, or a path. Spaces and the quotes that Cheat Engine puts around
 * names are let through. 1: a plain address in *addr; 2: static, in *p; -1: neither. */
int addr_parse(const char *text, uint64_t *addr, path_t *p) {
    char t[256];
    size_t n = 0;
    for (; *text; text++) if (!isspace((unsigned char)*text) && *text != '"') { if (n + 1 == sizeof t) return -1; t[n++] = *text; }
    t[n] = 0;
    const char *s = t;
    int open = 0;
    memset(p, 0, sizeof *p);
    while (*s == '[') { open++; s++; }
    if (open > PATH_MAX_STEPS) return -1;
    size_t k = strcspn(s, "+]");
    const char *e = s;
    if (!open && s[k] != '+' && hex(&e, addr) == 0 && !*e) return 1;
    if (!k || k >= sizeof p->mod) return -1;
    memcpy(p->mod, s, k);
    s += k;
    if (*s == '+') { s++; if (hex(&s, &p->base)) return -1; }
    while (*s) {
        uint64_t v = 0;
        if (*s++ != ']' || p->n == open) return -1;
        int neg = *s == '-';
        if (*s == '+' || *s == '-') { s++; if (hex(&s, &v) || v > 0x7fffffff) return -1; }
        p->off[p->n++] = neg ? -(int32_t)v : (int32_t)v;
    }
    return p->n == open ? 2 : -1;
}
