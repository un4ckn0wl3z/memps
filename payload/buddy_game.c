/* Which code changes this value? The part of buddy.c that knows the running game: takes the ways of a kept value,
 * lets buddy.c follow them through the code, and turns a function that was found into a hook for this one object. */
#include "app.h"
#include "asm.h"
#include "buddy.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WAYS  8
#define KEPT  40
typedef struct { buddy_t b; int way; } row_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, one = PTHREAD_MUTEX_INITIALIZER;
static pthread_t     worker;
static int           started, of, nrows, all, nways, type, functions, looked, seconds;
static uint64_t      place;
static char          name[64], said[160];
static path_t        ways[WAYS];
static row_t         rows[KEPT];
static atomic_int    busy, stop;
static atomic_ullong done, total;

static size_t get(void *me, uint64_t a, void *b, size_t n) { return sys_read(*(int *)me, a, b, n); }
static void window(void *me, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *carry, uint64_t first) { buddy_window(me, a, b, n, own, carry, first); }
static int by_points(const void *x, const void *y) { const row_t *a = x, *b = y; return a->b.points != b->b.points ? b->b.points - a->b.points : a->b.f < b->b.f ? -1 : a->b.f > b->b.f; }

static void *work(void *arg) {
    (void)arg;
    buddy_part_t *p[SWEEPERS] = { 0 };
    void *me[SWEEPERS];
    buddy_map_t *m = NULL;
    buddy_way_t w[WAYS];
    uint64_t starts[WAYS];
    int32_t via[WAYS];
    struct timespec a, z;
    int pid = of, n = nways, got = 0, seen = 0;
    const char *bad = NULL;
    buddy_t *b = malloc(4096 * sizeof *b);
    row_t *r = malloc((size_t)WAYS * 4096 * sizeof *r);
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < n; i++) {
        w[i] = (buddy_way_t){ .start = mod_base(pid, ways[i].mod) + ways[i].base, .n = ways[i].n, .size = type_size(type), .flt = type == T_F32 || type == T_F64 };
        for (int k = 0; k < w[i].n; k++) w[i].off[k] = ways[i].off[k];
        uint64_t q = w[i].start;
        for (int k = 1; k <= w[i].n && q; k++) { if (sys_read(pid, q, &q, 8) != 8) q = 0; w[i].live[k] = q; if (q) q += (uint64_t)(int64_t)w[i].off[k - 1]; }
        starts[i] = w[i].start;
        via[i] = w[i].n > 1 ? w[i].off[w[i].n - 2] : 0;
    }
    if (!b || !r) bad = "out of memory";
    for (int i = 0; i < SWEEPERS && !bad; i++) if (!(me[i] = p[i] = buddy_part(starts, via, n))) bad = "out of memory";
    if (!bad) bad = code_sweep(pid, 1, window, me, &stop, &done, &total);
    if (!bad && !(m = buddy_map(p, SWEEPERS))) bad = "out of memory";
    for (int i = 0; i < n && !bad; i++) {
        int k = 0, c = buddy_find(m, &w[i], get, &pid, &stop, b, 4096, &k);
        if (c < 0) bad = "out of memory";
        seen += k;
        for (int j = 0; j < c; j++) { /* found over more than one way: the better one */
            int q = 0;
            while (q < got && r[q].b.f != b[j].f) q++;
            if (q == got) r[got++] = (row_t){ b[j], i };
            else if (b[j].points > r[q].b.points) r[q] = (row_t){ b[j], i };
        }
    }
    if (!bad && atomic_load(&stop)) bad = "stopped";
    if (got) qsort(r, (size_t)got, sizeof *r, by_points);
    clock_gettime(CLOCK_MONOTONIC, &z);
    pthread_mutex_lock(&lock);
    nrows = bad ? 0 : got < KEPT ? got : KEPT;
    if (nrows) memcpy(rows, r, (size_t)nrows * sizeof *r);
    all = bad ? 0 : got;
    functions = m ? (int)buddy_functions(m) : 0;
    looked = seen;
    seconds = (int)(z.tv_sec - a.tv_sec);
    snprintf(said, sizeof said, "%s", bad ? bad : got ? "" : "none found: the game goes to this value another way, or over a table of functions");
    app_log("buddy: %s: %s, %d of %d functions, %d read closely, %d s", name, bad ? bad : "done", got, functions, looked, seconds);
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < SWEEPERS; i++) buddy_free(p[i]);
    buddy_map_free(m);
    free(b);
    free(r);
    atomic_store(&busy, 0);
    return NULL;
}

static void wait_for_it(void) { if (started) { pthread_join(worker, NULL); started = 0; } }
void buddy_cancel(void) { atomic_store(&stop, 1); }
void buddy_end(void) {
    pthread_mutex_lock(&one);
    atomic_store(&stop, 1);
    wait_for_it();
    pthread_mutex_lock(&lock);
    nrows = all = of = 0;
    *name = *said = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
}

int buddy_start(int pid, int id, char *err, size_t cap) {
    int rc = -1, t = 0;
    uint64_t at = 0;
    char label[64] = "";
    path_t p[WAYS];
    int n = table_paths(id, p, WAYS, &t, &at, label);
    pthread_mutex_lock(&one);
    if (n < 0) snprintf(err, cap, "it isn't in the list any more");
    else if (!type_size(t)) snprintf(err, cap, "this works for numbers");
    else if (!n) snprintf(err, cap, "save the value first: its ways over pointers are what is followed through the code. None of them leads to it now");
    else if (atomic_exchange(&busy, 1)) snprintf(err, cap, "one is running already");
    else {
        wait_for_it();
        pthread_mutex_lock(&lock);
        of = pid; type = t; place = at; nways = n; nrows = all = 0; *said = 0;
        memcpy(ways, p, sizeof ways);
        snprintf(name, sizeof name, "%s", label);
        pthread_mutex_unlock(&lock);
        atomic_store(&stop, 0);
        atomic_store(&done, 0);
        atomic_store(&total, 0);
        if ((started = pthread_create(&worker, NULL, work, NULL) == 0)) rc = 0;
        else { atomic_store(&busy, 0); snprintf(err, cap, "out of memory"); }
    }
    pthread_mutex_unlock(&one);
    return rc;
}

static const char *const ARGS[] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };
static const char *const LOW[] = { "edi", "esi", "edx", "ecx", "r8d", "r9d" };

/* The same object as the kept value: goes the way in the game's own code and compares. what: 0 always leave out;
 * 1 when the amount is below 0; 2 when it is above; 3 when it is a new value, lower than the one there now. */
static int draft(const row_t *r, int what, char *out, size_t cap, char *err, size_t ecap) {
    const buddy_t *b = &r->b;
    const path_t *w = &ways[r->way];
    const int flt = type == T_F32, wide = type == T_I64, k = b->amount;
    size_t at = 0;
#define PUT(...) at += (size_t)snprintf(out + at, at < cap ? cap - at : 0, __VA_ARGS__)
    if (b->arg < 0) { snprintf(err, ecap, "this function doesn't get the object as an argument, so it can't be told for whom it runs"); return -1; }
    if (what && k < 0) { snprintf(err, ecap, "this function isn't told an amount"); return -1; }
    if (what && !flt && type != T_I32 && !wide) { snprintf(err, ecap, "for this type write the hook yourself, under Own code"); return -1; }
    if (what && flt != (k < 4)) { snprintf(err, ecap, "this function isn't told an amount of this type"); return -1; }
    const char *much = "";
    for (int i = 0; i < 6; i++) if (k == i + 4) much = wide ? ARGS[i] : LOW[i];
    if (what == 1 && flt) PUT("vmovd eax, xmm%d\ntest eax, eax\njns ok\n", k);
    if (what == 1 && !flt) PUT("test %s, %s\njns ok\n", much, much);
    if (what == 2 && flt) PUT("vmovd eax, xmm%d\ntest eax, eax\njle ok\n", k);
    if (what == 2 && !flt) PUT("test %s, %s\njle ok\n", much, much);
    if (b->t == 0) PUT("lea rax, [%s+%llX]\n", w->mod, (unsigned long long)w->base);
    else PUT("mov rax, [%s+%llX]\ntest rax, rax\nje ok\n", w->mod, (unsigned long long)w->base);
    for (int i = 0; i + 1 < b->t; i++) PUT("mov rax, [rax%s%X]\ntest rax, rax\nje ok\n", w->off[i] < 0 ? "-" : "+", (unsigned)abs(w->off[i]));
    int32_t d = b->t ? w->off[b->t - 1] - b->rel : -b->rel;
    if (d) PUT("add rax, %s%X\n", d < 0 ? "-" : "", (unsigned)abs(d));
    PUT("cmp %s, rax\njne ok\n", ARGS[b->arg]);
    if (what == 3) {
        int32_t off = b->rel;
        for (int i = b->t; i < w->n; i++) { PUT("mov rax, [rax%s%X]\ntest rax, rax\nje ok\n", off < 0 ? "-" : "+", (unsigned)abs(off)); off = w->off[i]; }
        if (flt) PUT("vucomiss xmm%d, dword ptr [rax%s%X]\njae ok\n", k, off < 0 ? "-" : "+", (unsigned)abs(off));
        else PUT("cmp %s, [rax%s%X]\njge ok\n", much, off < 0 ? "-" : "+", (unsigned)abs(off));
    }
    PUT("ret\nok:\nold\n");
#undef PUT
    if (at >= cap) { snprintf(err, ecap, "the way is too long for a hook"); return -1; }
    return 0;
}

/* what as above. With code set only the text is made. */
int buddy_hook(int i, uint64_t f, int what, char *code, size_t room, uint64_t *at, char *label, size_t lroom, char *err, size_t cap) {
    static const char *const does[] = { "left out", "can't go down", "can't go down", "can't go down" };
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (i < 0 || i >= nrows || rows[i].b.f != f) snprintf(err, cap, "it isn't in the list any more");
    else if (what < 0 || what > 3) snprintf(err, cap, "there is no such hook");
    else if ((rc = draft(&rows[i], what, code, room, err, cap)) == 0) { *at = f; snprintf(label, lroom, "%.40s: %s, only this one", *name ? name : "Value", does[what]); }
    pthread_mutex_unlock(&lock);
    return rc;
}

/* What was the function told, when its calls were written down for this object? Numbers below 0 are what is taken off;
 * when the last one is what the value is now, it is told the new value; otherwise it takes off what it is told. */
static size_t told_json(const row_t *r, char *out, size_t cap) {
    uint64_t v[256];
    uint8_t cur[8] __attribute__((aligned(8))) = { 0 };
    int flt = type == T_F32, n = r->b.amount < 0 || (flt && r->b.amount > 1) ? 0 : calls_told(r->b.f, r->b.amount, v, 256), below = 0, above = 0;
    if (!n) return (size_t)snprintf(out, cap, "null");
    double lo = 0, hi = 0, last = 0, is = 0;
    float c;
    sys_read(of, place, cur, (size_t)type_size(type));
    memcpy(&c, cur, 4);
    is = flt ? c : type == T_I64 ? (double)*(const int64_t *)(const void *)cur : (double)*(const int32_t *)(const void *)cur;
    for (int i = 0; i < n; i++) {
        float x;
        uint32_t bits = (uint32_t)v[i];
        memcpy(&x, &bits, 4);
        double y = flt ? x : type == T_I64 ? (double)(int64_t)v[i] : (double)(int32_t)v[i];
        if (!(y > -1e30 && y < 1e30)) continue;
        below += y < 0;
        above += y > 0;
        if (!i) last = y; /* the newest is the first */
        if (!i || y < lo) lo = y;
        if (!i || y > hi) hi = y;
    }
    return (size_t)snprintf(out, cap, "{\"times\":%d,\"below\":%d,\"above\":%d,\"lowest\":%.6g,\"highest\":%.6g,\"suggest\":\"%s\"}", n, below, above, lo, hi, below ? "below" : last - is < 0.01 && is - last < 0.01 ? "lower" : "above");
}

char *buddy_json(size_t *len) {
    pthread_mutex_lock(&lock);
    char *out = malloc((size_t)nrows * 1300 + 1200), s[72], at[72], next[72], way[200], t[200];
    size_t p = 0;
    if (!out) { pthread_mutex_unlock(&lock); return NULL; }
    json_str(way, sizeof way, name);
    p += (size_t)sprintf(out, "{\"busy\":%s,\"done\":%llu,\"total\":%llu,\"name\":\"%s\",\"address\":\"%llx\",\"type\":\"%s\",\"ways\":%d,\"functions\":%d,\"read_closely\":%d,\"count\":%d,\"seconds\":%d,\"said\":\"%s\",\"rows\":[", atomic_load(&busy) ? "true" : "false", atomic_load(&done), atomic_load(&total), way, (unsigned long long)place, TYPE_NAMES[type], nways, functions, looked, all, seconds, said);
    for (int i = 0; i < nrows; i++) {
        const buddy_t *b = &rows[i].b;
        static const char *const sign[] = { "writes the value", "worked out from the old value", "adds or takes off", "told by how much", "takes a number", "compares it with 0", "sets a limit", "changes what the value is worked out from", "same kind of object, likely not certain" };
        mod_text(of, b->f, s, sizeof s);
        mod_text(of, b->at, at, sizeof at);
        *next = 0;
        if (b->next) mod_text(of, b->next, next, sizeof next);
        path_text(&ways[rows[i].way], way, sizeof way);
        told_json(&rows[i], t, sizeof t);
        p += (size_t)sprintf(out + p, "%s{\"i\":%d,\"f\":\"%llx\",\"function\":\"%s\",\"at\":\"%s\",\"calls\":\"%s\",\"points\":%d,\"steps\":%d,\"callers\":%d,\"object\":\"%s\",\"value_at\":%d,\"pointer\":%d,\"amount\":\"%s%s\",\"told\":%s,\"way\":\"%s\",\"signs\":[", i ? "," : "", i, (unsigned long long)b->f, s, at, next, b->points, b->level, b->callers, b->arg < 0 ? "" : ARGS[b->arg], b->rel, ways[rows[i].way].n - b->t, b->amount < 0 ? "" : b->amount < 4 ? "xmm" : ARGS[b->amount - 4], b->amount >= 0 && b->amount < 4 ? (const char *[]){ "0", "1", "2", "3" }[b->amount] : "", t, way);
        for (int k = 0, z = 0; k < 9; k++) if (b->signs & 1 << k) p += (size_t)sprintf(out + p, "%s\"%s\"", z++ ? "," : "", sign[k]);
        p += (size_t)sprintf(out + p, "]}");
    }
    p += (size_t)sprintf(out + p, "]}");
    pthread_mutex_unlock(&lock);
    *len = p;
    return out;
}

/* To write down its calls for this very object: the condition for calls.c, by the lower half of the address. */
int buddy_watch(int i, uint64_t f, char *when, size_t cap) {
    pthread_mutex_lock(&lock);
    int rc = i >= 0 && i < nrows && rows[i].b.f == f && rows[i].b.arg >= 0 ? 0 : -1;
    if (!rc) {
        const buddy_t *b = &rows[i].b;
        path_t p = ways[rows[i].way];
        uint64_t a;
        int32_t last = b->t ? p.off[b->t - 1] : 0;
        if (b->t == 0) a = mod_base(of, p.mod) + p.base - (uint64_t)(int64_t)b->rel;
        else { p.n = b->t; p.off[b->t - 1] = last - b->rel; a = ptr_walk(of, &p); }
        if (a) snprintf(when, cap, "%s = %X", LOW[b->arg], (unsigned)a); else rc = -1;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}
