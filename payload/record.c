/* Values over time: reads a few of them again and again for a while and remembers when they changed. One can
 * play meanwhile, and see afterwards which one went along with what happened. Reading only.
 *
 * What to read is a text, a line (or a part between semicolons) for each value: its type, its place, a name.
 *     f32 [[eboot.bin+1A2B30]+18]+4C health */
#include "app.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define ITEMS 16
#define MARKS 50

typedef struct { uint32_t ms; int ok; uint8_t b[8]; } point_t; /* from then on it was this; ok 0: not there */
typedef struct { int type, is_path, n, cap; uint64_t a; path_t way; char place[160], name[64]; point_t *p; } item_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t       worker;
static int             started, nitems, nmarks, hz, seconds, of;
static uint32_t        ms, samples;
static item_t          items[ITEMS];
static struct { uint32_t ms; char text[40]; } marks[MARKS];
static atomic_int      busy, stop;
static struct timespec begun;

static uint32_t since(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((t.tv_sec - begun.tv_sec) * 1000 + (t.tv_nsec - begun.tv_nsec) / 1000000);
}

static void look(int pid, const item_t *i, point_t *p) {
    size_t size = (size_t)type_size(i->type);
    uint64_t a = i->is_path ? ptr_walk(pid, &i->way) : i->a;
    memset(p, 0, sizeof *p);
    p->ok = a && mem_ok(pid, a, size, 0) && sys_read(pid, a, p->b, size) == size;
    if (!p->ok) memset(p->b, 0, sizeof p->b);
}

static int parse(int pid, const char *what, item_t *out, char *err, size_t cap) {
    int n = 0;
    while (*what) {
        char l[300], type[8], place[200];
        size_t w = strcspn(what, "\r\n;");
        int at = 0;
        if (w >= sizeof l) { snprintf(err, cap, "a line is too long"); return -1; }
        memcpy(l, what, w);
        l[w] = 0;
        what += w + (what[w] != 0);
        if (!l[strspn(l, " \t")]) continue;
        if (n == ITEMS) { snprintf(err, cap, "at most %d values at once", ITEMS); return -1; }
        item_t *i = &out[n];
        memset(i, 0, sizeof *i);
        if (sscanf(l, "%7s %199s%n", type, place, &at) != 2 || (i->type = type_of(type)) < 0 || !type_size(i->type)) { snprintf(err, cap, "write each value as type, place and name, such as: f32 [eboot.bin+1A2B30]+4C health. This isn't one: %.80s", l); return -1; }
        int k = addr_parse(place, &i->a, &i->way);
        if (k < 0) { snprintf(err, cap, "not an address: %.100s", place); return -1; }
        i->is_path = k == 2;
        if (k == 2 && !mod_base(pid, i->way.mod)) { snprintf(err, cap, "no module called %.39s is loaded", i->way.mod); return -1; }
        snprintf(i->place, sizeof i->place, "%.159s", place);
        const char *name = l + at + strspn(l + at, " \t");
        snprintf(i->name, sizeof i->name, "%.63s", name);
        for (size_t z = strlen(i->name); z && ((unsigned char)i->name[z - 1] & 0xc0) == 0x80 && strlen(name) > 63;) i->name[--z] = 0; /* no half letters */
        n++;
    }
    if (!n) snprintf(err, cap, "say which values");
    return n ? n : -1;
}

static void *work(void *arg) {
    (void)arg;
    pthread_mutex_lock(&lock);
    int pid = of, n = nitems, each = 1000 / hz;
    uint32_t end = (uint32_t)seconds * 1000;
    pthread_mutex_unlock(&lock);
    for (uint32_t next = 0; !atomic_load(&stop); next += (uint32_t)each) {
        uint32_t now = since();
        while (now < next && !atomic_load(&stop)) { usleep((next - now > 50 ? 50 : next - now) * 1000); now = since(); }
        if (now > next + (uint32_t)each) next = now;
        if (now >= end || !sys_alive(pid)) break;
        for (int i = 0; i < n; i++) {
            point_t p;
            look(pid, &items[i], &p); /* its place doesn't change while this runs */
            p.ms = now;
            pthread_mutex_lock(&lock);
            item_t *t = &items[i];
            const point_t *l = t->n ? &t->p[t->n - 1] : NULL;
            if ((!l || l->ok != p.ok || memcmp(l->b, p.b, 8)) && t->n < t->cap) t->p[t->n++] = p;
            pthread_mutex_unlock(&lock);
        }
        pthread_mutex_lock(&lock);
        ms = now;
        samples++;
        pthread_mutex_unlock(&lock);
    }
    pthread_mutex_lock(&lock);
    app_log("record: %d values, %u times in %.1f s", n, samples, ms / 1000.0);
    pthread_mutex_unlock(&lock);
    atomic_store(&busy, 0);
    return NULL;
}

/* Waits for it, and forgets everything. */
void record_end(void) {
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&one);
    atomic_store(&stop, 1);
    if (started) pthread_join(worker, NULL);
    pthread_mutex_lock(&lock);
    started = 0;
    for (int i = 0; i < nitems; i++) free(items[i].p);
    nitems = nmarks = 0;
    ms = samples = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
}
int record_busy(void) { return atomic_load(&busy); }
void record_stop(void) { atomic_store(&stop, 1); }

int record_start(int pid, const char *what, int rate, int secs, char *err, size_t cap) {
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
    item_t *t = calloc(ITEMS, sizeof *t);
    int n = t ? parse(pid, what, t, err, cap) : -1, rc = -1;
    if (!t) snprintf(err, cap, "out of memory");
    if (rate < 1 || rate > 30 || secs < 1 || secs > 600) { snprintf(err, cap, "1 to 30 times a second, for 1 to 600 seconds"); n = -1; }
    for (int i = 0; i < n; i++) { t[i].cap = rate * secs + 2; if (!(t[i].p = malloc((size_t)t[i].cap * sizeof(point_t)))) { while (i--) free(t[i].p); n = -1; snprintf(err, cap, "out of memory"); } }
    if (n > 0) {
        pthread_mutex_lock(&one);
        record_end();
        pthread_mutex_lock(&lock);
        memcpy(items, t, (size_t)n * sizeof *t);
        nitems = n;
        hz = rate;
        seconds = secs;
        of = pid;
        clock_gettime(CLOCK_MONOTONIC, &begun);
        atomic_store(&stop, 0);
        atomic_store(&busy, 1);
        started = pthread_create(&worker, NULL, work, NULL) == 0;
        if (!started) { atomic_store(&busy, 0); snprintf(err, cap, "out of memory"); } else rc = 0;
        pthread_mutex_unlock(&lock);
        pthread_mutex_unlock(&one);
    }
    free(t);
    return rc;
}

/* "This is the moment", said by the user while it runs. */
int record_mark(const char *text) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    if (atomic_load(&busy) && nmarks < MARKS) {
        marks[nmarks].ms = since();
        if (*text) snprintf(marks[nmarks].text, sizeof marks->text, "%s", text); else snprintf(marks[nmarks].text, sizeof marks->text, "%d", nmarks + 1);
        nmarks++;
        rc = 0;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

static double number(int type, const point_t *p) {
    int8_t a; int16_t b; int32_t c; int64_t d; float e; double f;
    switch (type) {
        case T_I8:  memcpy(&a, p->b, 1); return a;
        case T_I16: memcpy(&b, p->b, 2); return b;
        case T_I32: memcpy(&c, p->b, 4); return c;
        case T_I64: memcpy(&d, p->b, 8); return (double)d;
        case T_F32: memcpy(&e, p->b, 4); return e;
        default:    memcpy(&f, p->b, 8); return f;
    }
}
static int whole(double x) { return x - x == 0; } /* neither endless nor "not a number" */
/* For JSON: null when it isn't there or isn't a number. */
static void print(int type, const point_t *p, char out[40]) {
    if (!p->ok || !whole(number(type, p))) strcpy(out, "null"); else val_print(type, p->b, type_size(type), out, 40);
}

/* The changes of each, at most `most` for one: of many, the lowest and the highest of each stretch. */
char *record_json(int most, size_t *len) {
    pthread_mutex_lock(&lock);
    char *out = malloc((size_t)ITEMS * ((size_t)most * 60 + 1500) + MARKS * 300 + 500), v[40], w[40], x[40], j[500], k[1000];
    size_t at = 0;
    if (!out) { pthread_mutex_unlock(&lock); return NULL; }
    at += (size_t)sprintf(out, "{\"busy\":%s,\"ms\":%u,\"seconds\":%d,\"times_a_second\":%d,\"samples\":%u,\"marks\":[", atomic_load(&busy) ? "true" : "false", ms, seconds, hz, samples);
    for (int i = 0; i < nmarks; i++) { json_str(j, sizeof j, marks[i].text); at += (size_t)sprintf(out + at, "%s[%u,\"%s\"]", i ? "," : "", marks[i].ms, j); }
    at += (size_t)sprintf(out + at, "],\"items\":[");
    for (int i = 0; i < nitems; i++) {
        const item_t *t = &items[i];
        int lo = -1, hi = -1;
        for (int q = 0; q < t->n; q++) if (t->p[q].ok && whole(number(t->type, &t->p[q]))) {
            if (lo < 0 || number(t->type, &t->p[q]) < number(t->type, &t->p[lo])) lo = q;
            if (hi < 0 || number(t->type, &t->p[q]) > number(t->type, &t->p[hi])) hi = q;
        }
        strcpy(v, "null"); strcpy(w, "null"); strcpy(x, "null");
        if (lo >= 0) { print(t->type, &t->p[lo], v); print(t->type, &t->p[hi], w); }
        if (t->n) print(t->type, &t->p[t->n - 1], x);
        json_str(j, sizeof j, t->name);
        json_str(k, sizeof k, t->place);
        at += (size_t)sprintf(out + at, "%s{\"name\":\"%s\",\"place\":\"%s\",\"type\":\"%s\",\"min\":%s,\"max\":%s,\"last\":%s,\"changes\":%d,\"v\":[", i ? "," : "", j, k, TYPE_NAMES[t->type], v, w, x, t->n ? t->n - 1 : 0);
        int first = 1, all = t->n <= most, parts = all ? t->n : most / 2;
        for (int q = 0; q < parts; q++) {
            int a = all ? q : (int)((int64_t)t->n * q / parts), z = all ? q + 1 : (int)((int64_t)t->n * (q + 1) / parts), l = a, h = a;
            for (int c = a; c < z; c++) { if (number(t->type, &t->p[c]) < number(t->type, &t->p[l])) l = c; if (number(t->type, &t->p[c]) > number(t->type, &t->p[h])) h = c; }
            for (int s = 0; s < (l == h ? 1 : 2); s++) { const point_t *c = &t->p[s == (l > h) ? l : h]; print(t->type, c, v); at += (size_t)sprintf(out + at, "%s[%u,%s]", first ? "" : ",", c->ms, v); first = 0; }
        }
        at += (size_t)sprintf(out + at, "]}");
    }
    at += (size_t)sprintf(out + at, "]}");
    pthread_mutex_unlock(&lock);
    *len = at;
    return out;
}

/* The same values once, now. */
char *record_once(int pid, const char *what, size_t *len, char *err, size_t cap) {
    item_t *t = calloc(ITEMS, sizeof *t);
    int n = t ? parse(pid, what, t, err, cap) : -1;
    char *out = n > 0 ? malloc((size_t)n * 1700 + 10) : NULL, v[40], j[500], k[1000];
    size_t at = 0;
    if (!t || (n > 0 && !out)) snprintf(err, cap, "out of memory");
    for (int i = 0; out && i < n; i++) {
        point_t p;
        look(pid, &t[i], &p);
        print(t[i].type, &p, v);
        json_str(j, sizeof j, t[i].name);
        json_str(k, sizeof k, t[i].place);
        at += (size_t)sprintf(out + at, "%s{\"name\":\"%s\",\"place\":\"%s\",\"type\":\"%s\",\"value\":%s}", i ? "," : "[", j, k, TYPE_NAMES[t[i].type], v);
    }
    if (out) at += (size_t)sprintf(out + at, "]");
    free(t);
    *len = at;
    return out;
}
