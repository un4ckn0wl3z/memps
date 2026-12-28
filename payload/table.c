/* The addresses the user keeps, and those that are held at a value. */
#include "app.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ROWS 256
typedef struct {
    int      id, pid, type, len, hold, bad;
    uint64_t addr;
    val_t    v;       /* what it is held at */
    char     label[64];
} row_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static row_t rows[ROWS];
static int   count, last_id;

static row_t *find(int id) {
    for (int i = 0; i < count; i++) if (rows[i].id == id) return &rows[i];
    return NULL;
}

/* ?? in bytes leaves that byte as it is. */
static int poke(const row_t *r, const val_t *v) {
    uint8_t b[VAL_MAX], is[VAL_MAX];
    if (!mem_ok(r->pid, r->addr, (size_t)v->len, 1) || sys_read(r->pid, r->addr, is, (size_t)v->len) != (size_t)v->len) return -1;
    memcpy(b, v->b, (size_t)v->len);
    if (v->type == T_BYTES) for (int i = 0; i < v->len; i++) if (!v->mask[i]) b[i] = is[i];
    if (!memcmp(b, is, (size_t)v->len)) return 0;
    return sys_write(r->pid, r->addr, b, (size_t)v->len) == (size_t)v->len ? 0 : -1;
}

static void *hold(void *arg) {
    (void)arg;
    for (;;) {
        usleep(50 * 1000);
        pthread_mutex_lock(&lock);
        for (int i = 0; i < count; i++) if (rows[i].hold) rows[i].bad = poke(&rows[i], &rows[i].v) != 0;
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

void table_run(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, hold, NULL) != 0) app_log("table: values can't be held");
    else pthread_detach(t);
}

int table_add(int pid, uint64_t addr, int type, int len, const char *label) {
    if (type_size(type)) len = type_size(type);
    if (len < 1 || len > VAL_MAX || !mem_ok(pid, addr, (size_t)len, 0)) return -1;
    pthread_mutex_lock(&lock);
    int id = -1;
    for (int i = 0; i < count; i++) if (rows[i].addr == addr && rows[i].type == type && rows[i].len == len) id = rows[i].id;
    if (id < 0 && count < ROWS) {
        row_t *r = &rows[count++];
        memset(r, 0, sizeof *r);
        r->id = id = ++last_id;
        r->pid = pid;
        r->addr = addr;
        r->type = type;
        r->len = len;
        snprintf(r->label, sizeof r->label, "%s", label);
    }
    pthread_mutex_unlock(&lock);
    return id;
}

int table_set(int id, const char *s, char *err, size_t cap) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    val_t v;
    int rc = -1;
    if (!r) snprintf(err, cap, "it isn't in the list any more");
    else if (val_parse(r->type, s, &v)) snprintf(err, cap, "that value doesn't fit the type");
    else if (v.len > r->len && !type_size(r->type)) snprintf(err, cap, "at most %d bytes fit here", r->len);
    else if (poke(r, &v)) snprintf(err, cap, "this address can't be written to");
    else {
        rc = 0;
        if (r->hold) r->v = v;
        app_log("write: %llx = %s (%s)", (unsigned long long)r->addr, s, TYPE_NAMES[r->type]);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int table_hold(int id, int on) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    int rc = -1;
    if (r && !on) { r->hold = r->bad = 0; rc = 0; }
    else if (r) {
        memset(&r->v, 0, sizeof r->v);
        r->v.type = r->type;
        r->v.len = r->len;
        memset(r->v.mask, 0xff, sizeof r->v.mask);
        if (mem_ok(r->pid, r->addr, (size_t)r->len, 1) && sys_read(r->pid, r->addr, r->v.b, (size_t)r->len) == (size_t)r->len) { r->hold = 1; r->bad = 0; rc = 0; }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int table_label(int id, const char *label) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    if (r) snprintf(r->label, sizeof r->label, "%s", label);
    pthread_mutex_unlock(&lock);
    return r ? 0 : -1;
}

int table_del(int id) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    if (r) { memmove(r, r + 1, (size_t)(&rows[count] - (r + 1)) * sizeof *r); count--; }
    pthread_mutex_unlock(&lock);
    return r ? 0 : -1;
}

void table_clear(void) {
    pthread_mutex_lock(&lock);
    count = 0;
    pthread_mutex_unlock(&lock);
}

char *table_json(size_t *len) {
    size_t cap = ROWS * 1100 + 16, at = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    pthread_mutex_lock(&lock);
    at += (size_t)snprintf(out, cap, "[");
    for (int i = 0; i < count; i++) {
        row_t *r = &rows[i];
        uint8_t b[VAL_MAX];
        char v[VAL_MAX * 3 + 8] = "", jv[VAL_MAX * 6 + 8], jl[400];
        int there = sys_read(r->pid, r->addr, b, (size_t)r->len) == (size_t)r->len;
        if (there) val_print(r->type, b, r->len, v, sizeof v);
        json_str(jv, sizeof jv, v);
        json_str(jl, sizeof jl, r->label);
        at += (size_t)snprintf(out + at, cap - at, "%s{\"id\":%d,\"a\":\"%llx\",\"type\":\"%s\",\"label\":\"%s\",\"hold\":%s,\"bad\":%s,\"now\":%s%s%s}", i ? "," : "",
                               r->id, (unsigned long long)r->addr, TYPE_NAMES[r->type], jl, r->hold ? "true" : "false", r->bad ? "true" : "false",
                               there ? "\"" : "", there ? jv : "null", there ? "\"" : "");
    }
    at += (size_t)snprintf(out + at, cap - at, "]");
    pthread_mutex_unlock(&lock);
    *len = at;
    return out;
}
