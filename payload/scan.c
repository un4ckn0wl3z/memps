/* Finding values.
 *
 * Memory is gone through in windows of 1 MB. What is found goes to a file and not to
 * memory: a game leaves little of that, and "unknown value" begins with all there is.
 * Each window becomes one record, in whichever form is smaller:
 *   SPARSE  offsets and values, one by one
 *   DENSE   one bit for each place, and the window's whole content
 *   ZERO    as DENSE, but the content is nothing but zeros and left out
 * A next scan reads one file and writes the other; the old one stays for Undo. */
#include "app.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define WIN   (1u << 20)
#define ROOM  (WIN + VAL_MAX)
#define SPARE (1ll << 30) /* bytes to leave free on the disk */

const char *const OP_NAMES[OP_COUNT] = { "exact", "between", "greater", "less", "unknown", "changed", "same", "up", "down", "up_by", "down_by" };

enum { SPARSE = 1, DENSE, ZERO };
typedef struct {
    uint64_t addr;
    uint32_t len;   /* places in this window begin within len bytes */
    uint32_t dlen;  /* bytes of content: a value may reach past the window */
    uint32_t count;
    uint32_t kind;
} rec_t;

typedef struct { uint64_t at, before; } idx_t; /* a record's place in the file, and how many results come before it */

typedef struct {
    int      there, type, size, step, aligned, scans;
    uint64_t count;
    int      recs, cap;
    idx_t   *idx;
    int      file;  /* 0 or 1 */
} set_t;

typedef struct { int op, dec; val_t a, b; } want_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* for everything here but the numbers below */
static set_t       now, before;
static int         target;
static char        problem[200];
static double      took;
static pthread_t   worker;
static int         started; /* worker has to be joined */
static atomic_int  busy, stop;
static atomic_ullong done, total, hits_so_far;

static void path_of(int file, char *out, size_t cap) { snprintf(out, cap, "%s/scan.%d", SYS_DATA_DIR, file); }

/* ---------- comparing ---------- */

/* 12.3 as typed stands for everything that would be shown as 12.3. */
static double slack(const val_t *v) { return 0.5 * pow(10, -v->decimals); }

#define LOAD(T, p) ({ T v_; memcpy(&v_, (p), sizeof v_); v_; })

/* hit[i] stays 1 only where the value at i*step fits. OLD is only read by the ops that need it. */
#define LOOP(T, COND)                                                      \
    for (uint32_t i = 0; i < n; i++) {                                     \
        T c = LOAD(T, cur + (size_t)i * step);                             \
        T o = old ? LOAD(T, old + (size_t)i * ostep) : c;                  \
        (void)o;                                                           \
        hit[i] &= (uint8_t)(COND);                                         \
    }                                                                      \
    break

#define COMPARE_INT(NAME, T, U)                                                                              \
    static void NAME(const uint8_t *cur, uint32_t step, const uint8_t *old, uint32_t ostep, uint32_t n,     \
                     uint8_t *hit, const want_t *w) {                                                        \
        T a = LOAD(T, w->a.b), b = LOAD(T, w->b.b);                                                          \
        switch (w->op) {                                                                                     \
        case OP_EXACT:   LOOP(T, c == a);                                                                    \
        case OP_BETWEEN: LOOP(T, (c >= a) & (c <= b));                                                       \
        case OP_GREATER: LOOP(T, c > a);                                                                     \
        case OP_LESS:    LOOP(T, c < a);                                                                     \
        case OP_CHANGED: LOOP(T, c != o);                                                                    \
        case OP_SAME:    LOOP(T, c == o);                                                                    \
        case OP_UP:      LOOP(T, c > o);                                                                     \
        case OP_DOWN:    LOOP(T, c < o);                                                                     \
        case OP_UP_BY:   LOOP(T, (T)((U)c - (U)o) == a);                                                     \
        case OP_DOWN_BY: LOOP(T, (T)((U)o - (U)c) == a);                                                     \
        default: break;                                                                                      \
        }                                                                                                    \
    }
COMPARE_INT(cmp_i8, int8_t, uint8_t)
COMPARE_INT(cmp_i16, int16_t, uint16_t)
COMPARE_INT(cmp_i32, int32_t, uint32_t)
COMPARE_INT(cmp_i64, int64_t, uint64_t)

/* Not-a-number and infinity never fit. */
#define COMPARE_FLOAT(NAME, T, ABS, BIG)                                                                     \
    static void NAME(const uint8_t *cur, uint32_t step, const uint8_t *old, uint32_t ostep, uint32_t n,     \
                     uint8_t *hit, const want_t *w) {                                                        \
        T a = LOAD(T, w->a.b), b = LOAD(T, w->b.b), s = (T)slack(&w->a);                                     \
        /* far from zero one step between floats is more than what was typed */                              \
        T tiny = ABS(a) * (sizeof(T) == 4 ? (T)1.2e-7 : (T)2.3e-16);                                         \
        if (s < tiny) s = tiny;                                                                              \
        switch (w->op) {                                                                                     \
        case OP_EXACT:   LOOP(T, ABS(c - a) <= s);                                                           \
        case OP_BETWEEN: LOOP(T, (c >= a) & (c <= b));                                                       \
        case OP_GREATER: LOOP(T, (c > a) & (c <= BIG));                                                      \
        case OP_LESS:    LOOP(T, (c < a) & (c >= -BIG));                                                     \
        case OP_CHANGED: LOOP(T, (ABS(c) <= BIG) & (c != o));                                                \
        case OP_SAME:    LOOP(T, (ABS(c) <= BIG) & (c == o));                                                \
        case OP_UP:      LOOP(T, (c > o) & (c <= BIG));                                                      \
        case OP_DOWN:    LOOP(T, (c < o) & (c >= -BIG));                                                     \
        case OP_UP_BY:   LOOP(T, ABS((c - o) - a) <= s);                                                     \
        case OP_DOWN_BY: LOOP(T, ABS((o - c) - a) <= s);                                                     \
        default: break;                                                                                      \
        }                                                                                                    \
    }
COMPARE_FLOAT(cmp_f32, float, fabsf, __FLT_MAX__)
COMPARE_FLOAT(cmp_f64, double, fabs, __DBL_MAX__)

static void cmp_raw(const uint8_t *cur, uint32_t step, const uint8_t *old, uint32_t ostep, uint32_t n, uint8_t *hit, const want_t *w, uint32_t size) {
    for (uint32_t i = 0; i < n; i++) {
        if (!hit[i]) continue;
        const uint8_t *c = cur + (size_t)i * step;
        if (w->op == OP_EXACT) {
            uint32_t k = 0;
            if (w->a.type == T_TEXT) k = !memcmp(c, w->a.b, size) ? size : 0;
            else while (k < size && !((c[k] ^ w->a.b[k]) & w->a.mask[k])) k++;
            hit[i] = k == size;
        } else if (old) hit[i] = (memcmp(c, old + (size_t)i * ostep, size) == 0) == (w->op == OP_SAME);
    }
}

static void compare(int type, uint32_t size, const uint8_t *cur, uint32_t step, const uint8_t *old, uint32_t ostep, uint32_t n, uint8_t *hit, const want_t *w) {
    if (w->op == OP_UNKNOWN) return;
    switch (type) {
    case T_I8:  cmp_i8(cur, step, old, ostep, n, hit, w); break;
    case T_I16: cmp_i16(cur, step, old, ostep, n, hit, w); break;
    case T_I32: cmp_i32(cur, step, old, ostep, n, hit, w); break;
    case T_I64: cmp_i64(cur, step, old, ostep, n, hit, w); break;
    case T_F32: cmp_f32(cur, step, old, ostep, n, hit, w); break;
    case T_F64: cmp_f64(cur, step, old, ostep, n, hit, w); break;
    default:    cmp_raw(cur, step, old, ostep, n, hit, w, size); break;
    }
}

/* ---------- the files ---------- */

typedef struct {
    FILE    *f;
    set_t   *s;
    uint64_t at;
    uint8_t *bits;      /* WIN / 8 */
    uint32_t *off;      /* for SPARSE */
    uint8_t *vals;
    uint32_t noff;
} out_t;

static int emit(out_t *o, const void *p, size_t n) {
    if (n && fwrite(p, 1, n, o->f) != n) return -1;
    o->at += n;
    return 0;
}

/* Puts down what is left of one window. data is the content now, dlen bytes of it. */
static int put(out_t *o, uint64_t addr, uint32_t len, uint32_t dlen, const uint8_t *data, const uint8_t *hit, uint32_t n, uint32_t step, uint32_t size) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < n; i++) count += hit[i];
    if (!count) return 0;
    set_t *s = o->s;
    if (s->recs == s->cap) {
        int cap = s->cap ? s->cap * 2 : 1024;
        idx_t *x = realloc(s->idx, (size_t)cap * sizeof *x);
        if (!x) return -1;
        s->idx = x;
        s->cap = cap;
    }
    s->idx[s->recs++] = (idx_t){ o->at, s->count };
    s->count += count;
    rec_t r = { addr, len, dlen, count, SPARSE };
    size_t nb = (n + 7) / 8;
    if ((size_t)count * (4 + size) <= nb + dlen) {
        uint32_t k = 0;
        for (uint32_t i = 0; i < n; i++) if (hit[i]) {
            o->off[k] = i * step;
            memcpy(o->vals + (size_t)k++ * size, data + (size_t)i * step, size);
        }
        return emit(o, &r, sizeof r) || emit(o, o->off, (size_t)k * 4) || emit(o, o->vals, (size_t)k * size) ? -1 : 0;
    }
    memset(o->bits, 0, nb);
    for (uint32_t i = 0; i < n; i++) o->bits[i >> 3] |= (uint8_t)(hit[i] << (i & 7));
    r.kind = data[0] == 0 && !memcmp(data, data + 1, dlen - 1) ? ZERO : DENSE;
    return emit(o, &r, sizeof r) || emit(o, o->bits, nb) || (r.kind == DENSE && emit(o, data, dlen)) ? -1 : 0;
}

/* ---------- the work ---------- */

typedef struct { set_t from, to; want_t w; int pid, pause; } job_t;

typedef struct { uint8_t *cur, *old, *hit, *ok, *vals; uint32_t *off; uint8_t *bits; } bufs_t;

static void drop(set_t *s) { free(s->idx); memset(s, 0, sizeof *s); }

/* Places whose value touches a page that isn't there are out. */
static void holes(uint8_t *hit, uint32_t n, uint32_t step, uint32_t size, const uint8_t *ok, size_t len) {
    size_t pages = (len + SYS_PAGE - 1) / SYS_PAGE;
    for (size_t p = 0; p < pages; p++) {
        if (ok[p]) continue;
        size_t a = p * SYS_PAGE, b = a + SYS_PAGE, first = a >= size ? (a - size) / step + 1 : 0;
        for (size_t i = first; i < n && i * step < b; i++) hit[i] = 0;
    }
}

static const char *first_scan(job_t *j, out_t *o, bufs_t *b) {
    int n = 0;
    set_t *s = o->s;
    uint32_t size = (uint32_t)s->size, step = (uint32_t)s->step;
    map_t *m = mem_data(j->pid, &n);
    if (!m || !n) { free(m); return "nothing to read in this process"; }
    uint64_t sum = 0;
    for (int i = 0; i < n; i++) sum += m[i].end - m[i].start;
    atomic_store(&total, sum);
    const char *bad = NULL;
    size_t pages = 0;
    if (j->w.op == OP_UNKNOWN && sys_free_bytes(SYS_DATA_DIR) < (long long)(sum + sum / 8) + SPARE) bad = "not enough free space on the console for an unknown value scan";
    for (int i = 0; i < n && !bad; i++) {
        for (uint64_t a = m[i].start; a < m[i].end; a += WIN) {
            uint64_t left = m[i].end - a;
            uint32_t len = left < WIN ? (uint32_t)left : WIN;
            uint32_t dlen = left < len + size - 1 ? (uint32_t)left : len + size - 1;
            if (atomic_load(&stop)) { bad = "stopped"; break; }
            if (dlen >= size) {
                size_t got = mem_read(j->pid, a, b->cur, dlen, b->ok);
                pages += got;
                if (got) {
                    uint32_t places = (dlen - size) / step + 1;
                    if ((uint64_t)(places - 1) * step >= len) places = (len - 1) / step + 1;
                    memset(b->hit, 1, places);
                    compare(s->type, size, b->cur, step, NULL, 0, places, b->hit, &j->w);
                    holes(b->hit, places, step, size, b->ok, dlen);
                    if (put(o, a, len, dlen, b->cur, b->hit, places, step, size)) { bad = "the disk is full"; break; }
                } else if (!sys_alive(j->pid)) { bad = "the game is gone"; break; }
            }
            atomic_fetch_add(&done, len);
            atomic_store(&hits_so_far, s->count);
        }
    }
    free(m);
    return bad ? bad : pages ? NULL : "none of its memory could be read";
}

static const char *next_scan(job_t *j, out_t *o, bufs_t *b) {
    set_t *s = o->s;
    uint32_t size = (uint32_t)s->size, step = (uint32_t)s->step;
    char path[256];
    path_of(j->from.file, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return "the last results are gone";
    setvbuf(f, NULL, _IOFBF, 1 << 20);
    atomic_store(&total, (uint64_t)j->from.recs);
    const char *bad = NULL;
    rec_t r;
    for (int i = 0; i < j->from.recs && !bad; i++) {
        if (atomic_load(&stop)) { bad = "stopped"; break; }
        if (fread(&r, sizeof r, 1, f) != 1 || r.len > WIN || r.dlen > ROOM || r.count > WIN) { bad = "the last results can't be read"; break; }
        if (r.kind == SPARSE) {
            if (fread(b->off, 4, r.count, f) != r.count || fread(b->old, size, r.count, f) != r.count) { bad = "the last results can't be read"; break; }
            /* Read from the first place to the last, then line the values up like the old ones. */
            uint32_t from = b->off[0], span = b->off[r.count - 1] + size - from;
            uint64_t page = (r.addr + from) / SYS_PAGE * SYS_PAGE;
            uint32_t lead = (uint32_t)(r.addr + from - page);
            size_t got = mem_read(j->pid, page, b->cur, lead + span, b->ok);
            if (!got && !sys_alive(j->pid)) { bad = "the game is gone"; break; }
            for (uint32_t k = 0; k < r.count; k++) {
                uint32_t at = lead + b->off[k] - from;
                b->hit[k] = b->ok[at / SYS_PAGE] && b->ok[(at + size - 1) / SYS_PAGE];
                memcpy(b->vals + (size_t)k * size, b->cur + at, size);
            }
            compare(s->type, size, b->vals, size, b->old, size, r.count, b->hit, &j->w);
            uint32_t k2 = 0;
            for (uint32_t k = 0; k < r.count; k++) if (b->hit[k]) {
                b->off[k2] = b->off[k];
                memmove(b->vals + (size_t)k2++ * size, b->vals + (size_t)k * size, size);
            }
            if (k2) { /* sparse stays sparse */
                if (s->recs == s->cap) {
                    int cap = s->cap ? s->cap * 2 : 1024;
                    idx_t *x = realloc(s->idx, (size_t)cap * sizeof *x);
                    if (!x) { bad = "out of memory"; break; }
                    s->idx = x; s->cap = cap;
                }
                s->idx[s->recs++] = (idx_t){ o->at, s->count };
                s->count += k2;
                r.count = k2;
                if (emit(o, &r, sizeof r) || emit(o, b->off, (size_t)k2 * 4) || emit(o, b->vals, (size_t)k2 * size)) { bad = "the disk is full"; break; }
            }
        } else {
            uint32_t places = (r.dlen - size) / step + 1;
            if ((uint64_t)(places - 1) * step >= r.len) places = (r.len - 1) / step + 1;
            size_t nb = (places + 7) / 8;
            if (fread(b->bits, 1, nb, f) != nb || (r.kind == DENSE && fread(b->old, 1, r.dlen, f) != r.dlen)) { bad = "the last results can't be read"; break; }
            if (r.kind == ZERO) memset(b->old, 0, r.dlen);
            for (uint32_t k = 0; k < places; k++) b->hit[k] = b->bits[k >> 3] >> (k & 7) & 1;
            size_t got = mem_read(j->pid, r.addr, b->cur, r.dlen, b->ok);
            if (!got && !sys_alive(j->pid)) { bad = "the game is gone"; break; }
            compare(s->type, size, b->cur, step, b->old, step, places, b->hit, &j->w);
            holes(b->hit, places, step, size, b->ok, r.dlen);
            if (put(o, r.addr, r.len, r.dlen, b->cur, b->hit, places, step, size)) { bad = "the disk is full"; break; }
        }
        atomic_fetch_add(&done, 1);
        atomic_store(&hits_so_far, s->count);
    }
    fclose(f);
    return bad;
}

static void *work(void *arg) {
    job_t *j = arg;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    bufs_t b = { malloc(ROOM + SYS_PAGE), malloc((size_t)WIN * 9), malloc(WIN), malloc(ROOM / SYS_PAGE + 2), malloc((size_t)WIN * 9), malloc((size_t)WIN * 4), malloc(WIN / 8 + 1) };
    out_t o = { .s = &j->to, .bits = malloc(WIN / 8 + 1), .off = b.off, .vals = b.vals };
    char path[256];
    path_of(j->to.file, path, sizeof path);
    unlink(path);
    const char *bad = NULL;
    if (!b.cur || !b.old || !b.hit || !b.ok || !b.vals || !b.off || !b.bits || !o.bits) bad = "out of memory";
    else if (!(o.f = fopen(path, "wb"))) bad = "can't write to the console's disk";
    if (!bad) {
        setvbuf(o.f, NULL, _IOFBF, 1 << 20);
        int paused = j->pause && sys_pause(j->pid, 1) == 0;
        bad = j->from.there ? next_scan(j, &o, &b) : first_scan(j, &o, &b);
        if (paused) sys_pause(j->pid, 0);
    }
    if (o.f && fclose(o.f) != 0 && !bad) bad = "the disk is full";
    free(b.cur); free(b.old); free(b.hit); free(b.ok); free(b.vals); free(b.off); free(b.bits); free(o.bits);
    clock_gettime(CLOCK_MONOTONIC, &t1);

    pthread_mutex_lock(&lock);
    took = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    if (bad) {
        snprintf(problem, sizeof problem, "%s", bad);
        drop(&j->to);
        unlink(path);
        app_log("scan: %s after %.1f s", bad, took);
    } else {
        drop(&before);
        before = now;
        j->to.there = 1;
        j->to.scans = before.there ? before.scans + 1 : 1;
        now = j->to;
        app_log("scan: %s %s, %llu found in %.1f s", TYPE_NAMES[now.type], OP_NAMES[j->w.op], (unsigned long long)now.count, took);
    }
    atomic_store(&busy, 0);
    pthread_mutex_unlock(&lock);
    free(j);
    return NULL;
}

/* With the lock held and nothing running. */
static int launch(job_t *j, char *err, size_t cap) {
    if (started) { pthread_join(worker, NULL); started = 0; }
    *problem = 0;
    atomic_store(&done, 0);
    atomic_store(&total, 0);
    atomic_store(&hits_so_far, 0);
    atomic_store(&stop, 0);
    atomic_store(&busy, 1);
    if (pthread_create(&worker, NULL, work, j) != 0) {
        atomic_store(&busy, 0);
        free(j);
        snprintf(err, cap, "could not start");
        return -1;
    }
    started = 1;
    return 0;
}

static int wants(int type, int op, const char *v, const char *v2, want_t *w, char *err, size_t cap) {
    int raw = type == T_TEXT || type == T_BYTES;
    w->op = op;
    if (raw && op != OP_EXACT && op != OP_CHANGED && op != OP_SAME) { snprintf(err, cap, "text and bytes can only be searched for as they are"); return -1; }
    if (op == OP_EXACT || op == OP_BETWEEN || op == OP_GREATER || op == OP_LESS || op == OP_UP_BY || op == OP_DOWN_BY)
        if (val_parse(type, v, &w->a)) { snprintf(err, cap, "that value doesn't fit the type"); return -1; }
    if (op == OP_BETWEEN && val_parse(type, v2, &w->b)) { snprintf(err, cap, "the second value doesn't fit the type"); return -1; }
    return 0;
}

int scan_start(int pid, int type, int op, const char *v, const char *v2, int aligned, int pause, char *err, size_t cap) {
    want_t w;
    memset(&w, 0, sizeof w);
    if (op > OP_UNKNOWN) { snprintf(err, cap, "that only works for a next scan"); return -1; }
    if (wants(type, op, v, v2, &w, err, cap)) return -1;
    pthread_mutex_lock(&lock);
    int rc = -1;
    job_t *j = NULL;
    if (atomic_load(&busy)) snprintf(err, cap, "a scan is running");
    else if (!(j = calloc(1, sizeof *j))) snprintf(err, cap, "out of memory");
    else {
        drop(&now);
        drop(&before);
        target = j->pid = pid;
        j->pause = pause;
        j->w = w;
        j->to.type = type;
        j->to.size = type_size(type) ? type_size(type) : w.a.len;
        j->to.aligned = aligned;
        j->to.step = !aligned || type >= T_TEXT ? 1 : j->to.size < 4 ? j->to.size : 4;
        j->to.file = 0;
        rc = launch(j, err, cap);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int scan_next(int op, const char *v, const char *v2, int pause, char *err, size_t cap) {
    pthread_mutex_lock(&lock);
    int rc = -1;
    job_t *j = calloc(1, sizeof *j);
    if (!j) snprintf(err, cap, "out of memory");
    else if (atomic_load(&busy)) snprintf(err, cap, "a scan is running");
    else if (!now.there) snprintf(err, cap, "make a first scan first");
    else if (op == OP_UNKNOWN) snprintf(err, cap, "that only works for a first scan");
    else if (wants(now.type, op, v, v2, &j->w, err, cap) == 0) {
        if (now.type >= T_TEXT && op == OP_EXACT && j->w.a.len != now.size) snprintf(err, cap, "it has to be as long as in the first scan");
        else {
            j->pid = target;
            j->pause = pause;
            j->from = now;
            j->to = now;
            j->to.idx = NULL;
            j->to.recs = j->to.cap = 0;
            j->to.count = 0;
            j->to.file = !now.file;
            /* Its file is about to be written over. */
            drop(&before);
            rc = launch(j, err, cap);
            j = NULL;
        }
    }
    free(j);
    pthread_mutex_unlock(&lock);
    return rc;
}

void scan_cancel(void) { atomic_store(&stop, 1); }

int scan_undo(void) {
    pthread_mutex_lock(&lock);
    int ok = !atomic_load(&busy) && before.there;
    if (ok) {
        drop(&now);
        now = before;
        memset(&before, 0, sizeof before);
        *problem = 0;
    }
    pthread_mutex_unlock(&lock);
    return ok ? 0 : -1;
}

void scan_reset(void) {
    for (;;) {
        pthread_mutex_lock(&lock);
        if (!atomic_load(&busy)) break;
        atomic_store(&stop, 1);
        pthread_mutex_unlock(&lock);
        usleep(20 * 1000);
    }
    if (started) { pthread_join(worker, NULL); started = 0; }
    drop(&now);
    drop(&before);
    *problem = 0;
    for (int i = 0; i < 2; i++) {
        char path[256];
        path_of(i, path, sizeof path);
        unlink(path);
    }
    pthread_mutex_unlock(&lock);
}

size_t scan_state(char *out, size_t cap) {
    pthread_mutex_lock(&lock);
    int b = atomic_load(&busy);
    int n = snprintf(out, cap, "{\"busy\":%s,\"done\":%llu,\"total\":%llu,\"there\":%s,\"count\":%llu,\"scans\":%d,\"type\":\"%s\",\"aligned\":%s,\"undo\":%s,\"took\":%.2f,\"error\":\"%s\"}",
                     b ? "true" : "false", atomic_load(&done), atomic_load(&total), now.there ? "true" : "false",
                     b ? atomic_load(&hits_so_far) : (unsigned long long)now.count, now.scans, now.there ? TYPE_NAMES[now.type] : "",
                     now.aligned ? "true" : "false", before.there ? "true" : "false", took, problem);
    pthread_mutex_unlock(&lock);
    return (size_t)n;
}

/* Up to n results from the from-th on, with the value then and the value now. */
char *scan_results(uint64_t from, int n, size_t *len) {
    size_t cap = (size_t)n * 1000 + 200, at = 0;
    char *out = malloc(cap);
    uint8_t *buf = malloc((size_t)WIN * 9);
    uint32_t *off = malloc((size_t)WIN * 4);
    if (!out || !buf || !off) { free(out); free(buf); free(off); return NULL; }
    pthread_mutex_lock(&lock);
    at += (size_t)snprintf(out, cap, "{\"count\":%llu,\"items\":[", (unsigned long long)now.count);
    int have = 0, i = 0, size = now.size, step = now.step;
    /* While a next scan runs, its input is still there: it only writes the other file. */
    for (int lo = 0, hi = now.recs; lo < hi;) { int mid = (lo + hi) / 2; if (now.idx[mid].before <= from) { i = mid; lo = mid + 1; } else hi = mid; }
    char path[256];
    path_of(now.file, path, sizeof path);
    FILE *f = now.there && from < now.count ? fopen(path, "rb") : NULL;
    for (; f && i < now.recs && have < n; i++) {
        rec_t r;
        if (fseeko(f, (off_t)now.idx[i].at, SEEK_SET) || fread(&r, sizeof r, 1, f) != 1 || r.count > WIN || r.dlen > ROOM) break;
        uint32_t k = 0, places = 0;
        if (r.kind == SPARSE) { if (fread(off, 4, r.count, f) != r.count || fread(buf, (size_t)size, r.count, f) != r.count) break; }
        else {
            places = (r.dlen - (uint32_t)size) / (uint32_t)step + 1;
            if ((uint64_t)(places - 1) * (uint32_t)step >= r.len) places = (r.len - 1) / (uint32_t)step + 1;
            size_t nb = (places + 7) / 8;
            uint8_t *bits = buf + ROOM;
            if (fread(bits, 1, nb, f) != nb) break;
            if (r.kind == ZERO) memset(buf, 0, r.dlen);
            else if (fread(buf, 1, r.dlen, f) != r.dlen) break;
            for (uint32_t p = 0; p < places; p++) if (bits[p >> 3] >> (p & 7) & 1) off[k++] = p * (uint32_t)step;
        }
        uint64_t skip = from > now.idx[i].before ? from - now.idx[i].before : 0;
        for (uint32_t c = (uint32_t)skip; c < r.count && have < n; c++, have++) {
            uint8_t cur[VAL_MAX];
            char a[VAL_MAX * 3 + 8], b[VAL_MAX * 3 + 8], ja[VAL_MAX * 6 + 8], jb[VAL_MAX * 6 + 8];
            val_print(now.type, r.kind == SPARSE ? buf + (size_t)c * (size_t)size : buf + off[c], size, a, sizeof a);
            int there = sys_read(target, r.addr + off[c], cur, (size_t)size) == (size_t)size;
            if (there) val_print(now.type, cur, size, b, sizeof b); else *b = 0;
            json_str(ja, sizeof ja, a);
            json_str(jb, sizeof jb, b);
            char st[72];
            mod_text(target, r.addr + off[c], st, sizeof st);
            at += (size_t)snprintf(out + at, cap - at, "%s{\"a\":\"%llx\",\"s\":\"%s\",\"was\":\"%s\",\"now\":%s%s%s}", have ? "," : "",
                                   (unsigned long long)(r.addr + off[c]), st, ja, there ? "\"" : "", there ? jb : "null", there ? "\"" : "");
        }
    }
    if (f) fclose(f);
    at += (size_t)snprintf(out + at, cap - at, "],\"size\":%d}", size);
    pthread_mutex_unlock(&lock);
    free(buf);
    free(off);
    *len = at;
    return out;
}
