/* Finding values.
 *
 * Memory is gone through in windows of 1 MB. What is found goes to a file and not to
 * memory: a game leaves little of that, and "unknown value" begins with all there is.
 * Each window becomes one record, in whichever form is smaller:
 *   SPARSE  offsets and values, one by one
 *   DENSE   one bit for each place, and the window's whole content
 *   SAME    as DENSE, but the content was written before, for another type
 *   ZERO    as DENSE, but the content is nothing but zeros and left out
 * With "all types" a window has one record for each type, and the content only once.
 * A next scan reads one file and writes another. The last one stays for Undo, and the
 * first one to compare with, so there are three. */
#include "app.h"
#include "hidden.h"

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

enum { SPARSE = 1, DENSE, SAME, ZERO };
typedef struct {
    uint64_t addr;
    uint64_t content; /* where it is in the file, for DENSE and SAME */
    uint32_t len;   /* places in this window begin within len bytes */
    uint32_t dlen;  /* bytes of content: a value may reach past the window */
    uint32_t count;
    uint16_t kind, type;
} rec_t;

typedef struct { uint64_t at, before; } idx_t; /* a record's place in the file, and how many results come before it */

typedef struct {
    int      there, type, aligned, scans;
    uint32_t aim;   /* hidden numbers: what they were when they were looked for last */
    int      size;  /* of text and bytes; numbers have that of their type */
    uint64_t count;
    int      recs, cap;
    idx_t   *idx;
    int      file;  /* 0 to 2 */
} set_t;

typedef struct { int op, on; val_t a, b; } want_t; /* on: this type is looked for */

/* In the order they are shown: the usual ones first. Single bytes fit nearly everywhere and are left out. */
static const int ALL[] = { T_I32, T_F32, T_F64, T_I64, T_I16 };
#define ALL_N 5

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* for everything here but the numbers below */
static set_t       now, before, first; /* first has no idx: it is only read from end to end */
static int         target;
static char        problem[200];
static double      took;
static pthread_t   worker;
static int         started; /* worker has to be joined */
static atomic_int  busy, stop;
static atomic_ullong done, total, hits_so_far;

static uint32_t size_in(const set_t *s, int type) { return type_size(type) ? (uint32_t)type_size(type) : (uint32_t)s->size; }
static uint32_t step_in(const set_t *s, int type) { uint32_t n = size_in(s, type); return !s->aligned || type == T_TEXT || type == T_BYTES ? 1 : n < 4 ? n : 4; }
static uint32_t places_in(const rec_t *r, uint32_t size, uint32_t step) {
    uint32_t n = (r->dlen - size) / step + 1;
    return (uint64_t)(n - 1) * step >= r->len ? (r->len - 1) / step + 1 : n;
}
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
    case T_HIDDEN:
        if (w->op != OP_EXACT) cmp_raw(cur, step, old, ostep, n, hit, w, size);
        else if (!old) hidden_find(cur, step, n, LOAD(uint32_t, w->a.b), hit);
        else for (uint32_t i = 0; i < n; i++) if (hit[i]) hit[i] = (uint8_t)hidden_is(cur + (size_t)i * step, LOAD(uint32_t, w->a.b), old + (size_t)i * ostep, LOAD(uint32_t, w->b.b), NULL);
        break;
    default:    cmp_raw(cur, step, old, ostep, n, hit, w, size); break;
    }
}

/* ---------- the files ---------- */

#define NONE UINT64_MAX
typedef struct {
    FILE    *f;
    set_t   *s;
    uint64_t at;
    uint64_t window, content; /* the window whose content was written last, and where */
    uint8_t *bits;            /* WIN / 8 */
    uint32_t *off;            /* for SPARSE */
    uint8_t *vals;
} out_t;

static int emit(out_t *o, const void *p, size_t n) {
    if (n && fwrite(p, 1, n, o->f) != n) return -1;
    o->at += n;
    return 0;
}

static int note(out_t *o, uint32_t count) {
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
    return 0;
}

static int put_sparse(out_t *o, rec_t r, uint32_t size) {
    r.kind = SPARSE;
    return !r.count ? 0 : note(o, r.count) || emit(o, &r, sizeof r) || emit(o, o->off, (size_t)r.count * 4) || emit(o, o->vals, (size_t)r.count * size) ? -1 : 0;
}

/* Puts down what is left of one window for one type. data is the content now, r.dlen bytes of it. */
static int put(out_t *o, rec_t r, const uint8_t *data, const uint8_t *hit, uint32_t n, uint32_t step, uint32_t size) {
    r.count = 0;
    for (uint32_t i = 0; i < n; i++) r.count += hit[i];
    if (!r.count) return 0;
    size_t nb = (n + 7) / 8;
    int there = o->window == r.addr;
    if ((size_t)r.count * (4 + size) <= nb + (there ? 0 : r.dlen)) {
        uint32_t k = 0;
        for (uint32_t i = 0; i < n; i++) if (hit[i]) {
            o->off[k] = i * step;
            memcpy(o->vals + (size_t)k++ * size, data + (size_t)i * step, size);
        }
        return put_sparse(o, r, size);
    }
    memset(o->bits, 0, nb);
    for (uint32_t i = 0; i < n; i++) o->bits[i >> 3] |= (uint8_t)(hit[i] << (i & 7));
    r.kind = there ? SAME : data[0] == 0 && !memcmp(data, data + 1, r.dlen - 1) ? ZERO : DENSE;
    if (note(o, r.count)) return -1;
    if (r.kind == DENSE) { o->window = r.addr; o->content = o->at + sizeof r + nb; }
    r.content = r.kind == ZERO ? NONE : o->content;
    return emit(o, &r, sizeof r) || emit(o, o->bits, nb) || (r.kind == DENSE && emit(o, data, r.dlen)) ? -1 : 0;
}

/* Reads a file from end to end, one record at a time. */
typedef struct {
    FILE    *f;
    int      left;      /* records */
    rec_t    r;
    uint64_t have;      /* which content `data` holds */
    uint32_t n;         /* places, unless SPARSE */
    uint8_t *data;      /* the window's content */
    uint8_t *vals;      /* SPARSE: the values, one behind the other */
    uint32_t *off;      /* SPARSE */
    uint8_t *bits;
} in_t;

static void in_close(in_t *in) { if (in->f) fclose(in->f); free(in->data); free(in->vals); free(in->off); free(in->bits); memset(in, 0, sizeof *in); }
static int in_open(in_t *in, const set_t *s) {
    char path[256];
    path_of(s->file, path, sizeof path);
    *in = (in_t){ .f = fopen(path, "rb"), .left = s->recs, .have = NONE, .data = malloc(ROOM), .vals = malloc((size_t)WIN * 9), .off = malloc((size_t)WIN * 4), .bits = malloc(WIN / 8 + 1) };
    if (!in->f || !in->data || !in->vals || !in->off || !in->bits) { in_close(in); return -1; }
    setvbuf(in->f, NULL, _IOFBF, 1 << 20);
    return 0;
}
/* 1, 0 at the end, -1 when it can't be read */
static int in_next(in_t *in, const set_t *s) {
    rec_t *r = &in->r;
    if (!in->left) return 0;
    in->left--;
    if (fread(r, sizeof *r, 1, in->f) != 1 || r->len > WIN || r->dlen > ROOM || r->count > WIN || !r->count || r->type >= T_COUNT) return -1;
    uint32_t size = size_in(s, r->type);
    if (r->kind == SPARSE) return fread(in->off, 4, r->count, in->f) == r->count && fread(in->vals, size, r->count, in->f) == r->count ? 1 : -1;
    in->n = places_in(r, size, step_in(s, r->type));
    size_t nb = (in->n + 7) / 8;
    if (fread(in->bits, 1, nb, in->f) != nb) return -1;
    if (r->kind == ZERO) { memset(in->data, 0, r->dlen); in->have = NONE; }
    else if (r->kind == DENSE) { if (fread(in->data, 1, r->dlen, in->f) != r->dlen) return -1; in->have = r->content; }
    else if (in->have != r->content) {
        off_t back = ftello(in->f);
        if (fseeko(in->f, (off_t)r->content, SEEK_SET) || fread(in->data, 1, r->dlen, in->f) != r->dlen || fseeko(in->f, back, SEEK_SET)) return -1;
        in->have = r->content;
    }
    return 1;
}

/* ---------- the work ---------- */

typedef struct { set_t from, to, first; want_t w[T_COUNT]; int op, pid, pause, vs_first; } job_t;

typedef struct { uint8_t *cur, *hit, *ok, *vals, *old; uint32_t *off; } bufs_t;

static void drop(set_t *s) { free(s->idx); memset(s, 0, sizeof *s); }

/* Places whose value touches a page that isn't there are out. */
static void holes(uint8_t *hit, uint32_t n, uint32_t step, uint32_t size, const uint8_t *ok, size_t len) {
    size_t pages = (len + SYS_PAGE - 1) / SYS_PAGE;
    for (size_t p = 0; p < pages; p++) {
        if (ok[p]) continue;
        size_t a = p * SYS_PAGE, b = a + SYS_PAGE, from = a >= size ? (a - size) / step + 1 : 0;
        for (size_t i = from; i < n && i * step < b; i++) hit[i] = 0;
    }
}

/* Now and then: a console with a full disk is no fun. */
static int full(const set_t *s) { return s->recs % 64 == 63 && sys_free_bytes(SYS_DATA_DIR) < SPARE / 2; }

static const char *first_scan(job_t *j, out_t *o, bufs_t *b) {
    int n = 0;
    set_t *s = o->s;
    uint32_t most = 0;
    for (int t = 0; t < T_COUNT; t++) if (j->w[t].on && size_in(s, t) > most) most = size_in(s, t);
    map_t *m = mem_data(j->pid, &n);
    if (!m || !n) { free(m); return "nothing to read in this process"; }
    uint64_t sum = 0;
    for (int i = 0; i < n; i++) sum += m[i].end - m[i].start;
    atomic_store(&total, sum);
    const char *bad = NULL;
    size_t pages = 0;
    if (j->op == OP_UNKNOWN && sys_free_bytes(SYS_DATA_DIR) < (long long)(sum + sum / 4) + SPARE) bad = "not enough free space on the console for an unknown value scan";
    for (int i = 0; i < n && !bad; i++) {
        for (uint64_t a = m[i].start; a < m[i].end && !bad; a += WIN) {
            uint64_t left = m[i].end - a;
            rec_t r = { .addr = a, .len = left < WIN ? (uint32_t)left : WIN };
            r.dlen = left < r.len + most - 1 ? (uint32_t)left : r.len + most - 1;
            if (atomic_load(&stop)) { bad = "stopped"; break; }
            size_t got = mem_read(j->pid, a, b->cur, r.dlen, b->ok);
            pages += got;
            if (!got && !sys_alive(j->pid)) { bad = "the game is gone"; break; }
            for (int k = 0; got && k < T_COUNT; k++) {
                int t = k < ALL_N ? ALL[k] : k == ALL_N ? T_I8 : k; /* the order they are shown in */
                if (!j->w[t].on) continue;
                uint32_t size = size_in(s, t), step = step_in(s, t);
                if (r.dlen < size) continue;
                uint32_t places = places_in(&r, size, step);
                r.type = (uint16_t)t;
                memset(b->hit, 1, places);
                compare(t, size, b->cur, step, NULL, 0, places, b->hit, &j->w[t]);
                holes(b->hit, places, step, size, b->ok, r.dlen);
                if (put(o, r, b->cur, b->hit, places, step, size) || full(s)) { bad = "the disk is full"; break; }
            }
            atomic_fetch_add(&done, r.len);
            atomic_store(&hits_so_far, s->count);
        }
    }
    free(m);
    return bad ? bad : pages ? NULL : "none of its memory could be read";
}

/* The values of the first scan for the places of r, in the form that r has them: all that is
 * found now was found then, and both files go through memory in the same order. */
static int then(in_t *fi, const set_t *fs, const in_t *in, uint32_t size, uint8_t *old) {
    const rec_t *r = &in->r;
    while (fi->r.addr != r->addr || fi->r.type != r->type || !fi->r.count) if (in_next(fi, fs) != 1) return -1;
    const rec_t *q = &fi->r;
    if (r->kind != SPARSE) {
        if (q->kind != SPARSE) memcpy(old, fi->data, r->dlen < q->dlen ? r->dlen : q->dlen);
        else for (uint32_t i = 0; i < q->count; i++) memcpy(old + fi->off[i], fi->vals + (size_t)i * size, size);
        return 0;
    }
    uint32_t i = 0;
    for (uint32_t k = 0; k < r->count; k++) {
        const uint8_t *v = fi->data + in->off[k];
        if (q->kind == SPARSE) {
            while (i < q->count && fi->off[i] < in->off[k]) i++;
            if (i == q->count || fi->off[i] != in->off[k]) return -1;
            v = fi->vals + (size_t)i * size;
        }
        memcpy(old + (size_t)k * size, v, size);
    }
    return 0;
}

static const char *next_scan(job_t *j, out_t *o, bufs_t *b) {
    static const char lost[] = "the last results can't be read";
    set_t *s = o->s;
    in_t in, fi = { 0 };
    if (in_open(&in, &j->from)) return lost;
    if (j->vs_first && in_open(&fi, &j->first)) { in_close(&in); return "the first scan's results can't be read"; }
    atomic_store(&total, (uint64_t)j->from.recs);
    const char *bad = NULL;
    uint64_t cached = NONE; /* the window that cur holds */
    int more;
    while (!bad && (more = in_next(&in, &j->from)) != 0) {
        if (more < 0) { bad = lost; break; }
        if (atomic_load(&stop)) { bad = "stopped"; break; }
        rec_t r = in.r;
        const want_t *w = &j->w[r.type];
        uint32_t size = size_in(s, r.type), step = step_in(s, r.type);
        if (!w->on) { atomic_fetch_add(&done, 1); continue; } /* 100.5 is no whole number */
        const uint8_t *old = r.kind == SPARSE ? in.vals : in.data;
        if (j->vs_first) { if (then(&fi, &j->first, &in, size, b->old)) { bad = "the first scan's results can't be read"; break; } old = b->old; }
        if (r.kind == SPARSE) {
            /* Read from the first place to the last, then line the values up like the old ones. */
            uint32_t from = in.off[0], span = in.off[r.count - 1] + size - from, lead;
            if (cached == r.addr) { lead = 0; from = 0; }
            else {
                uint64_t page = (r.addr + from) / SYS_PAGE * SYS_PAGE;
                lead = (uint32_t)(r.addr + from - page);
                cached = o->window = NONE;
                if (!mem_read(j->pid, page, b->cur, lead + span, b->ok) && !sys_alive(j->pid)) { bad = "the game is gone"; break; }
            }
            for (uint32_t k = 0; k < r.count; k++) {
                uint32_t at = lead + in.off[k] - from;
                b->hit[k] = b->ok[at / SYS_PAGE] && b->ok[(at + size - 1) / SYS_PAGE];
                memcpy(b->vals + (size_t)k * size, b->cur + at, size);
            }
            compare(r.type, size, b->vals, size, old, size, r.count, b->hit, w);
            uint32_t k2 = 0;
            for (uint32_t k = 0; k < r.count; k++) if (b->hit[k]) {
                b->off[k2] = in.off[k];
                memmove(b->vals + (size_t)k2++ * size, b->vals + (size_t)k * size, size);
            }
            r.count = k2;
            if (put_sparse(o, r, size)) bad = "the disk is full";
        } else {
            for (uint32_t k = 0; k < in.n; k++) b->hit[k] = in.bits[k >> 3] >> (k & 7) & 1;
            if (cached != r.addr) {
                o->window = NONE;
                if (!mem_read(j->pid, r.addr, b->cur, r.dlen, b->ok) && !sys_alive(j->pid)) { bad = "the game is gone"; break; }
                cached = r.addr;
            }
            compare(r.type, size, b->cur, step, old, step, in.n, b->hit, w);
            holes(b->hit, in.n, step, size, b->ok, r.dlen);
            if (put(o, r, b->cur, b->hit, in.n, step, size)) bad = "the disk is full";
        }
        if (!bad && full(s)) bad = "the disk is full";
        atomic_fetch_add(&done, 1);
        atomic_store(&hits_so_far, s->count);
    }
    in_close(&in);
    in_close(&fi);
    return bad;
}

static void *work(void *arg) {
    job_t *j = arg;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    bufs_t b = { malloc(ROOM + SYS_PAGE), malloc(WIN), malloc(ROOM / SYS_PAGE + 2), malloc((size_t)WIN * 9), malloc((size_t)WIN * 9), malloc((size_t)WIN * 4) };
    out_t o = { .s = &j->to, .window = NONE, .bits = malloc(WIN / 8 + 1), .off = b.off, .vals = b.vals };
    char path[256];
    path_of(j->to.file, path, sizeof path);
    unlink(path);
    const char *bad = NULL;
    if (!b.cur || !b.old || !b.hit || !b.ok || !b.vals || !b.off || !o.bits) bad = "out of memory";
    else if (!(o.f = fopen(path, "wb"))) bad = "can't write to the console's disk";
    if (!bad) {
        setvbuf(o.f, NULL, _IOFBF, 1 << 20);
        int paused = j->pause && sys_pause(j->pid, 1) == 0;
        bad = j->from.there ? next_scan(j, &o, &b) : first_scan(j, &o, &b);
        if (paused) sys_pause(j->pid, 0);
    }
    if (o.f && fclose(o.f) != 0 && !bad) bad = "the disk is full";
    free(b.cur); free(b.old); free(b.hit); free(b.ok); free(b.vals); free(b.off); free(o.bits);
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
        if (now.scans == 1) { first = now; first.idx = NULL; }
        app_log("scan: %s %s%s, %llu found in %.1f s", now.type == T_ALL ? "all" : TYPE_NAMES[now.type], OP_NAMES[j->op], j->vs_first ? " since the first" : "", (unsigned long long)now.count, took);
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

/* What is looked for, for each type that it can be. */
static int wants(int type, int op, const char *v, const char *v2, want_t *w, char *err, size_t cap) {
    int raw = type == T_TEXT || type == T_BYTES, any = 0;
    int one = op == OP_EXACT || op == OP_BETWEEN || op == OP_GREATER || op == OP_LESS || op == OP_UP_BY || op == OP_DOWN_BY;
    if (type == T_HIDDEN && op != OP_EXACT) { snprintf(err, cap, "a hidden number can only be searched for by what it is"); return -1; }
    if (raw && op != OP_EXACT && op != OP_CHANGED && op != OP_SAME) { snprintf(err, cap, "text and bytes can only be searched for as they are"); return -1; }
    snprintf(err, cap, "that value doesn't fit the type");
    for (int i = 0; i < (type == T_ALL ? ALL_N : 1); i++) {
        int t = type == T_ALL ? ALL[i] : type;
        w[t].op = op;
        w[t].on = (!one || val_parse(t, v, &w[t].a) == 0) && (op != OP_BETWEEN || val_parse(t, v2, &w[t].b) == 0);
        any |= w[t].on;
    }
    return any ? 0 : -1;
}

int scan_start(int pid, int type, int op, const char *v, const char *v2, int aligned, int pause, char *err, size_t cap) {
    if (op > OP_UNKNOWN) { snprintf(err, cap, "that only works for a next scan"); return -1; }
    job_t *j = calloc(1, sizeof *j);
    if (!j) { snprintf(err, cap, "out of memory"); return -1; }
    if (wants(type, op, v, v2, j->w, err, cap)) { free(j); return -1; }
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (atomic_load(&busy)) snprintf(err, cap, "a scan is running");
    else {
        drop(&now);
        drop(&before);
        drop(&first);
        target = j->pid = pid;
        j->pause = pause;
        j->op = op;
        j->to.type = type;
        j->to.size = type == T_ALL ? 0 : j->w[type].a.len;
        j->to.aligned = aligned;
        if (type == T_HIDDEN) j->to.aim = LOAD(uint32_t, j->w[type].a.b);
        rc = launch(j, err, cap);
        j = NULL;
    }
    pthread_mutex_unlock(&lock);
    free(j);
    return rc;
}

int scan_next(int op, const char *v, const char *v2, int vs_first, int pause, char *err, size_t cap) {
    pthread_mutex_lock(&lock);
    int rc = -1;
    job_t *j = calloc(1, sizeof *j);
    if (!j) snprintf(err, cap, "out of memory");
    else if (atomic_load(&busy)) snprintf(err, cap, "a scan is running");
    else if (!now.there) snprintf(err, cap, "make a first scan first");
    else if (op == OP_UNKNOWN) snprintf(err, cap, "that only works for a first scan");
    else if (wants(now.type, op, v, v2, j->w, err, cap) == 0) {
        if ((now.type == T_TEXT || now.type == T_BYTES) && op == OP_EXACT && j->w[now.type].a.len != now.size) snprintf(err, cap, "it has to be as long as in the first scan");
        else {
            j->pid = target;
            j->pause = pause;
            j->op = op;
            j->from = now;
            j->first = first;
            j->vs_first = vs_first && op >= OP_CHANGED && now.file != first.file; /* else it is the same thing */
            j->to = now;
            if (now.type == T_HIDDEN) { memcpy(j->w[T_HIDDEN].b.b, &now.aim, 4); j->to.aim = LOAD(uint32_t, j->w[T_HIDDEN].a.b); }
            j->to.idx = NULL;
            j->to.recs = j->to.cap = 0;
            j->to.count = 0;
            /* The one for Undo gives way. */
            drop(&before);
            j->to.file = 0;
            while (j->to.file == now.file || j->to.file == first.file) j->to.file++;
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
    drop(&first);
    *problem = 0;
    for (int i = 0; i < 3; i++) {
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
                     b ? atomic_load(&hits_so_far) : (unsigned long long)now.count, now.scans, !now.there ? "" : now.type == T_ALL ? "all" : TYPE_NAMES[now.type],
                     now.aligned ? "true" : "false", before.there ? "true" : "false", took, problem);
    pthread_mutex_unlock(&lock);
    return (size_t)n;
}

/* Up to n results from the from-th on, with the value then and the value now. */
char *scan_results(uint64_t from, int n, size_t *len) {
    size_t cap = (size_t)n * 1020 + 200, at = 0;
    char *out = malloc(cap);
    uint8_t *buf = malloc((size_t)WIN * 9);
    uint32_t *off = malloc((size_t)WIN * 4);
    if (!out || !buf || !off) { free(out); free(buf); free(off); return NULL; }
    pthread_mutex_lock(&lock);
    at += (size_t)snprintf(out, cap, "{\"count\":%llu,\"items\":[", (unsigned long long)now.count);
    int have = 0, i = 0;
    /* While a next scan runs, its input is still there: it only writes another file. */
    for (int lo = 0, hi = now.recs; lo < hi;) { int mid = (lo + hi) / 2; if (now.idx[mid].before <= from) { i = mid; lo = mid + 1; } else hi = mid; }
    char path[256];
    path_of(now.file, path, sizeof path);
    FILE *f = now.there && from < now.count ? fopen(path, "rb") : NULL;
    for (; f && i < now.recs && have < n; i++) {
        rec_t r;
        if (fseeko(f, (off_t)now.idx[i].at, SEEK_SET) || fread(&r, sizeof r, 1, f) != 1 || r.count > WIN || r.dlen > ROOM || r.len > WIN || r.type >= T_COUNT) break;
        uint32_t size = size_in(&now, r.type), step = step_in(&now, r.type);
        if (r.kind == SPARSE) { if (fread(off, 4, r.count, f) != r.count || fread(buf, size, r.count, f) != r.count) break; }
        else {
            uint32_t k = 0, places = places_in(&r, size, step);
            size_t nb = (places + 7) / 8;
            uint8_t *bits = buf + ROOM;
            if (fread(bits, 1, nb, f) != nb) break;
            if (r.kind == ZERO) memset(buf, 0, r.dlen);
            else if (fseeko(f, (off_t)r.content, SEEK_SET) || fread(buf, 1, r.dlen, f) != r.dlen) break;
            for (uint32_t p = 0; p < places; p++) if (bits[p >> 3] >> (p & 7) & 1) off[k++] = p * step;
        }
        uint64_t skip = from > now.idx[i].before ? from - now.idx[i].before : 0;
        for (uint32_t c = (uint32_t)skip; c < r.count && have < n; c++, have++) {
            uint8_t cur[VAL_MAX];
            char a[VAL_MAX * 3 + 8], b[VAL_MAX * 3 + 8], ja[VAL_MAX * 6 + 8], jb[VAL_MAX * 6 + 8], st[72];
            const uint8_t *was = r.kind == SPARSE ? buf + (size_t)c * size : buf + off[c];
            how_t h = { 0, 0 };
            int hid = r.type == T_HIDDEN;
            if (!hid) val_print(r.type, was, (int)size, a, sizeof a);
            else { hidden_is(was, now.aim, NULL, 0, &h); snprintf(a, sizeof a, "%d", (int32_t)now.aim); }
            int there = sys_read(target, r.addr + off[c], cur, size) == size;
            if (there && !hid) val_print(r.type, cur, (int)size, b, sizeof b); else *b = 0;
            if (there && hid) snprintf(b, sizeof b, "%d", (int32_t)hidden_read(cur, h));
            char how[40] = "";
            if (hid) snprintf(how, sizeof how, h.r == HIDDEN_XOR ? ",\"hidden\":\"xor\"" : ",\"hidden\":\"r=%X s=%d\"", h.r, h.s);
            json_str(ja, sizeof ja, a);
            json_str(jb, sizeof jb, b);
            mod_text(target, r.addr + off[c], st, sizeof st);
            at += (size_t)snprintf(out + at, cap - at, "%s{\"a\":\"%llx\",\"t\":\"%s\",\"s\":\"%s\",\"was\":\"%s\",\"now\":%s%s%s%s}", have ? "," : "",
                                   (unsigned long long)(r.addr + off[c]), hid ? "i64" : TYPE_NAMES[r.type], st, ja, there ? "\"" : "", there ? jb : "null", there ? "\"" : "", how);
        }
    }
    if (f) fclose(f);
    at += (size_t)snprintf(out + at, cap - at, "],\"size\":%d}", now.size);
    pthread_mutex_unlock(&lock);
    free(buf);
    free(off);
    *len = at;
    return out;
}
