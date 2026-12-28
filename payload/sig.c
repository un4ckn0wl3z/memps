/* After an update of the game all static places lie elsewhere, but most of the code is the same, only that
 * the distances in it are others. So for a place these are kept: the bytes from an instruction that uses
 * it on, with ?? for all that moves. Found once, and only once, in the new version, the instruction says
 * where the place is now. On the PC this is known as a signature scan.
 *
 * In /data/memps/saved/<title>.sigs, one on each line:
 *   sig <version> <module>+<place> <add> <disp> <end> <bytes>  */
#include "sig.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MANY  4000
#define TRIES 4096 /* patterns looked for at once */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static sign_t *all;
static int    count;
static char   key[40];

void sig_text(const sign_t *s, char out[SIG_LONG * 2 + 1]) { *out = 0; for (int i = 0; i < s->len; i++) sprintf(out + i * 2, s->m[i] ? "%02x" : "??", s->b[i]); }
int sig_parse(const char *t, sign_t *s) {
    int n = 0, fixed = 0;
    for (; *t; n++) {
        while (*t == ' ') t++;
        if (!*t) break;
        if (n == SIG_LONG) return -1;
        unsigned v = 0;
        if (t[0] == '?' && t[1] == '?') s->m[n] = 0;
        else if (isxdigit((unsigned char)t[0]) && isxdigit((unsigned char)t[1]) && sscanf(t, "%2x", &v) == 1) { s->m[n] = 1; fixed++; }
        else return -1;
        s->b[n] = (uint8_t)v;
        t += 2;
    }
    s->len = (uint8_t)n;
    return fixed >= 8 && s->end <= n && s->disp + 4 <= s->end && !s->m[s->disp] && !s->m[s->disp + 1] && !s->m[s->disp + 2] && !s->m[s->disp + 3] ? 0 : -1;
}

static int same(const sign_t *a, const sign_t *b) { return !strcmp(a->ver, b->ver) && !strcmp(a->mod, b->mod) && a->off == b->off && a->add == b->add && a->len == b->len && !memcmp(a->m, b->m, a->len) && !memcmp(a->b, b->b, a->len); }

int sig_add(const sign_t *s) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    if (!all) all = malloc(MANY * sizeof *all);
    int there = 0;
    for (int i = 0; all && i < count && !there; i++) there = same(&all[i], s);
    if (all && !there && count < MANY) { all[count++] = *s; rc = 0; }
    pthread_mutex_unlock(&lock);
    return rc;
}

static void file_of(char *out, size_t cap) { snprintf(out, cap, "%s/saved/%s.sigs", SYS_DATA_DIR, key); }

int sig_store(void) {
    char p[256], t[264], b[SIG_LONG * 2 + 1];
    int bad = 1;
    if (TRAINER) return 0;
    pthread_mutex_lock(&lock);
    if (*key && count) {
        file_of(p, sizeof p);
        snprintf(t, sizeof t, "%s.new", p);
        FILE *f = fopen(t, "w");
        for (int i = 0; f && i < count; i++) { sig_text(&all[i], b); fprintf(f, "sig %s %s+%llX %d %d %d %s\n", *all[i].ver ? all[i].ver : "-", all[i].mod, (unsigned long long)all[i].off, all[i].add, all[i].disp, all[i].end, b); }
        bad = !f || ferror(f);
        if (f && fclose(f) != 0) bad = 1;
        if (bad || rename(t, p) != 0) { unlink(t); app_log("signatures: could not be saved"); bad = 1; }
    }
    pthread_mutex_unlock(&lock);
    return bad ? -1 : 0;
}

void sig_open(const char *k) {
    char p[256], l[400], ver[17], at[72], hex[SIG_LONG * 2 + 2];
    pthread_mutex_lock(&lock);
    count = 0;
    snprintf(key, sizeof key, "%s", k);
    file_of(p, sizeof p);
    pthread_mutex_unlock(&lock);
    FILE *f = fopen(p, "r");
    while (f && fgets(l, sizeof l, f)) {
        sign_t s;
        int add, disp, end;
        uint64_t a;
        path_t w;
        memset(&s, 0, sizeof s);
        if (sscanf(l, "sig %16s %71s %d %d %d %129s", ver, at, &add, &disp, &end, hex) != 6 || addr_parse(at, &a, &w) != 2 || w.n || disp < 1 || end > SIG_LONG || disp >= end) continue;
        snprintf(s.ver, sizeof s.ver, "%s", strcmp(ver, "-") ? ver : "");
        memcpy(s.mod, w.mod, sizeof s.mod);
        s.off = w.base;
        s.add = add;
        s.disp = (uint8_t)disp;
        s.end = (uint8_t)end;
        if (sig_parse(hex, &s) == 0) sig_add(&s);
    }
    if (f) fclose(f);
}
void sig_close(void) { pthread_mutex_lock(&lock); count = 0; *key = 0; pthread_mutex_unlock(&lock); }

int sig_for(const char *ver, const char *mod, uint64_t off, sign_t *out, int max) {
    int n = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count && n < max; i++) if (all[i].off == off && !strcmp(all[i].mod, mod) && !strcmp(all[i].ver, ver)) out[n++] = all[i];
    pthread_mutex_unlock(&lock);
    return n;
}

/* ---------- looking for many at once ---------- */

/* Four known bytes in a row that aren't too common; they are looked up in a table at every place. */
static int anchor(const sign_t *s) {
    int best = -1, worth = 0;
    for (int i = 0; i + 4 <= s->len; i++) {
        if (!s->m[i] || !s->m[i + 1] || !s->m[i + 2] || !s->m[i + 3]) continue;
        int w = 1;
        for (int k = 0; k < 4; k++) w += s->b[i + k] != 0 && s->b[i + k] != 0xff && s->b[i + k] != 0xcc && s->b[i + k] != 0x48 && s->b[i + k] != 0x90;
        if (w > worth) { worth = w; best = i; }
    }
    return best;
}
typedef struct { const sign_t *s; int n; int16_t *next, *head; int8_t *at; atomic_int *hits; _Atomic uint64_t *where; } many_t;
static uint32_t four(const uint8_t *b) { uint32_t v; memcpy(&v, b, 4); return v; }
static uint16_t hash(uint32_t v) { return (uint16_t)((v * 2654435761u) >> 16); }

static void window(void *me, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *carry, uint64_t first) {
    const many_t *m = me;
    (void)carry;
    (void)first;
    /* The anchor lies up to SIG_LONG bytes behind the beginning, and the beginning is what has to be ours. */
    for (size_t i = 0; i + 4 <= n; i++)
        for (int k = m->head[hash(four(b + i))]; k >= 0; k = m->next[k]) {
            const sign_t *s = &m->s[k];
            if (i < (size_t)m->at[k]) continue;
            size_t at = i - (size_t)m->at[k];
            if (at >= own || at + s->len > n) continue;
            int q = 0;
            while (q < s->len && (!s->m[q] || b[at + (size_t)q] == s->b[q])) q++;
            if (q < s->len) continue;
            int32_t d;
            memcpy(&d, b + at + s->disp, 4);
            /* The same code twice is fine when it is about the same place. */
            uint64_t now = a + at + s->end + (uint64_t)(int64_t)d + (uint64_t)(int64_t)s->add, none = 0;
            if (atomic_compare_exchange_strong(&m->where[k], &none, now)) atomic_fetch_add(&m->hits[k], 1);
            else if (none != now) atomic_fetch_add(&m->hits[k], 1);
        }
}

const char *sig_find(int pid, const sign_t *s, int n, uint64_t *at, atomic_int *stop, atomic_ullong *done, atomic_ullong *total) {
    many_t m = { .s = s, .n = n, .next = malloc((size_t)n * 2 + 2), .head = malloc(65536 * 2), .at = malloc((size_t)n + 1), .hits = calloc((size_t)n + 1, sizeof(atomic_int)), .where = calloc((size_t)n + 1, 8) };
    const char *bad = !m.next || !m.head || !m.at || !m.hits || !m.where ? "out of memory" : NULL;
    if (!bad) {
        memset(m.head, 0xff, 65536 * 2);
        for (int i = 0; i < n; i++) {
            int k = anchor(&s[i]);
            m.at[i] = (int8_t)k;
            m.next[i] = -1;
            if (k < 0) continue;
            uint16_t h = hash(four(s[i].b + k));
            m.next[i] = m.head[h];
            m.head[h] = (int16_t)i;
        }
        void *me[SWEEPERS];
        for (int i = 0; i < SWEEPERS; i++) me[i] = &m;
        bad = code_sweep(pid, 0, window, me, stop, done, total);
    }
    for (int i = 0; i < n; i++) at[i] = !bad && atomic_load(&m.hits[i]) == 1 ? atomic_load(&m.where[i]) : 0;
    free(m.next); free(m.head); free(m.at); free(m.hits); free(m.where);
    return bad;
}

/* ---------- making them ---------- */

/* The bytes of whole instructions from `at` on, with ?? where a distance or an address stands. */
static int cut(int pid, uint64_t at, int32_t add, int want, sign_t *s) {
    uint8_t b[SIG_LONG + 16];
    size_t got = sys_read(pid, at, b, sizeof b);
    int p = 0, fixed = 0;
    s->add = add;
    while (p < want) {
        ZydisDecodedInstruction in;
        char t[72];
        if ((size_t)p >= got || !ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b + p, got - (size_t)p, &in)) || p + in.length > SIG_LONG) break;
        memcpy(s->b + p, b + p, in.length);
        memset(s->m + p, 1, in.length);
        int rip = in.attributes & ZYDIS_ATTRIB_HAS_MODRM && in.raw.modrm.mod == 0 && in.raw.modrm.rm == 5;
        if (!p) { if (!rip || in.raw.disp.size != 32) return -1; s->disp = in.raw.disp.offset; s->end = in.length; }
        if (rip) memset(s->m + p + in.raw.disp.offset, 0, 4);
        for (int k = 0; k < 2; k++) if (in.raw.imm[k].size >= 32 && (in.raw.imm[k].is_relative || mod_text(pid, in.raw.imm[k].value.u, t, sizeof t))) memset(s->m + p + in.raw.imm[k].offset, 0, in.raw.imm[k].size / 8);
        p += in.length;
        if (in.meta.category == ZYDIS_CATEGORY_RET || in.meta.category == ZYDIS_CATEGORY_UNCOND_BR) break; /* what follows belongs to something else */
    }
    s->len = (uint8_t)p;
    for (int i = 0; i < p; i++) { fixed += s->m[i]; if (!s->m[i]) s->b[i] = 0; }
    return fixed >= 8 ? 0 : -1;
}

int sig_make(int pid, const char *ver, const uint64_t *place, int n, const refs_t *r, atomic_int *stop, atomic_ullong *done, atomic_ullong *total) {
    static const int LENGTHS[] = { 24, 60 };
    sign_t *s = calloc(TRIES, sizeof *s);
    int *of = malloc(TRIES * sizeof *of), k = 0, nmods = 0, made = 0;
    uint64_t *at = malloc(TRIES * sizeof *at);
    mod_t *mods = mod_list(pid, &nmods);
    code_ready();
    for (int i = 0; s && of && at && mods && i < n; i++) {
        const mod_t *in = mod_in(mods, nmods, place[i]);
        ref_t ref[8];
        int c = in ? refs_to(r, place[i], ref) : 0;
        sign_t have[1];
        if (!in || sig_for(ver, in->name, place[i] - in->base, have, 1)) continue; /* it has some */
        for (int q = 0; q < c; q++) for (int l = 0; l < 2 && k < TRIES; l++) {
            memset(&s[k], 0, sizeof *s);
            if (cut(pid, ref[q].at, ref[q].add, LENGTHS[l], &s[k])) continue;
            snprintf(s[k].ver, sizeof s[k].ver, "%s", ver);
            memcpy(s[k].mod, in->name, sizeof s[k].mod);
            s[k].off = place[i] - in->base;
            of[k++] = i;
        }
    }
    if (k && !sig_find(pid, s, k, at, stop, done, total))
        for (int i = 0; i < k;) {
            int kept = 0, e = i;
            for (; e < k && of[e] == of[i]; e++) if (at[e] == place[of[e]] && kept < 3 && (!kept || s[e].len != s[e - 1].len || memcmp(s[e].b, s[e - 1].b, 24))) kept += sig_add(&s[e]) == 0;
            made += kept > 0;
            i = e;
        }
    app_log("signatures: for %d of %d static places", made, n);
    if (made) sig_store();
    free(s); free(of); free(at); free(mods);
    return made;
}
