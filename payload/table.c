/* The addresses the user keeps, those that are held at a value, and those saved for next time.
 *
 * A saved row has paths instead of an address. Several, because on the first day nobody knows
 * which of them is the one the game really uses: they vote. When a later start shows that some
 * lead elsewhere (the user finds the value once more and says so), those are thrown out. */
#include "app.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define ROWS 256
typedef struct {
    int      id, pid, type, len, hold, bad;
    uint64_t addr;      /* 0: a saved one that leads nowhere yet */
    val_t    v;         /* what it is held at */
    int      has_v;     /* v is worth saving */
    char     label[64];
    path_t  *paths;     /* NULL: not saved */
    int      npaths, agree;
    path_t   best;
    char     version[17]; /* of the game, when it was saved */
} row_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static row_t    rows[ROWS];
static int      count, last_id;
static char     key[40], version[17]; /* the game that is open */
static char     said[200]; /* how the last search went */

static row_t *find(int id) {
    for (int i = 0; i < count; i++) if (rows[i].id == id) return &rows[i];
    return NULL;
}
static void remove_row(row_t *r) {
    free(r->paths);
    memmove(r, r + 1, (size_t)(&rows[count] - (r + 1)) * sizeof *r);
    count--;
}

/* ---------- the file ---------- */

static void file_of(char *out, size_t cap) { snprintf(out, cap, "%s/saved/%s.txt", SYS_DATA_DIR, key); }

/* row <type> <len> <version> <value in hex, or -> <name>
 * path <module>+<place in it> <distance>…   (0.2.0 left out the module when it was eboot.bin) */
static int store(void) {
    char p[256], tmp[260];
    if (!*key) return -1;
    file_of(p, sizeof p);
    snprintf(tmp, sizeof tmp, "%s.new", p);
    int any = 0;
    for (int i = 0; i < count; i++) any |= rows[i].paths != NULL;
    if (!any) { unlink(p); return 0; }
    FILE *f = fopen(tmp, "w");
    if (!f) { app_log("saved: %s can't be written (%s)", tmp, strerror(errno)); return -1; }
    for (int i = 0; i < count; i++) {
        const row_t *r = &rows[i];
        if (!r->paths) continue;
        char hex[VAL_MAX * 2 + 1] = "-";
        if (r->has_v) for (int k = 0; k < r->v.len; k++) snprintf(hex + k * 2, 3, "%02x", r->v.b[k]);
        fprintf(f, "row %s %d %s %s %s\n", TYPE_NAMES[r->type], r->len, *r->version ? r->version : "-", hex, r->label);
        for (int k = 0; k < r->npaths; k++) {
            fprintf(f, "path %s+%llx", r->paths[k].mod, (unsigned long long)r->paths[k].base);
            for (int d = 0; d < r->paths[k].n; d++) fprintf(f, " %x", (unsigned)r->paths[k].off[d]);
            fputc('\n', f);
        }
    }
    int bad = fflush(f) != 0 || fsync(fileno(f)) != 0;
    bad |= fclose(f) != 0;
    if (bad || rename(tmp, p) != 0) { unlink(tmp); app_log("saved: the file could not be written"); return -1; }
    return 0;
}

static void load(int pid) {
    char p[256], l[512];
    file_of(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    row_t *r = NULL;
    while (fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        char type[8], ver[17], hex[VAL_MAX * 2 + 2];
        int len, at = 0;
        if (sscanf(l, "row %7s %d %16s %129s%n", type, &len, ver, hex, &at) == 4 && at) {
            r = NULL;
            int t = type_of(type);
            if (t < 0 || len < 1 || len > VAL_MAX || (type_size(t) && type_size(t) != len) || count == ROWS) continue;
            path_t *paths = calloc(PATHS, sizeof *paths);
            if (!paths) break;
            r = &rows[count++];
            memset(r, 0, sizeof *r);
            r->id = ++last_id;
            r->pid = pid;
            r->type = t;
            r->len = len;
            r->paths = paths;
            snprintf(r->version, sizeof r->version, "%s", strcmp(ver, "-") ? ver : "");
            snprintf(r->label, sizeof r->label, "%s", l[at] == ' ' ? l + at + 1 : "");
            r->v.type = t;
            r->v.len = len;
            memset(r->v.mask, 0xff, sizeof r->v.mask);
            r->has_v = strlen(hex) == (size_t)len * 2;
            for (int k = 0; k < len && r->has_v; k++) { unsigned b; if (sscanf(hex + k * 2, "%2x", &b) == 1) r->v.b[k] = (uint8_t)b; else r->has_v = 0; }
        } else if (r && !strncmp(l, "path ", 5) && r->npaths < PATHS) {
            path_t *q = &r->paths[r->npaths];
            char *s = l + 5, *e, *plus = strchr(s, '+');
            size_t m = plus ? (size_t)(plus - s) : 0;
            memset(q, 0, sizeof *q);
            if (m >= sizeof q->mod) continue;
            if (m) { memcpy(q->mod, s, m); s = plus + 1; } else strcpy(q->mod, "eboot.bin");
            q->base = strtoull(s, &e, 16);
            int ok = e != s;
            while (ok && *(s = e) && q->n < PATH_MAX_STEPS) { long v = strtol(s, &e, 16); if (e == s) break; q->off[q->n++] = (int32_t)v; }
            if (ok) r->npaths++;
        }
    }
    fclose(f);
    for (int i = count - 1; i >= 0; i--) if (rows[i].paths && !rows[i].npaths) remove_row(&rows[i]);
    if (count) app_log("saved: %d values for %s", count, key);
}

/* ---------- where saved rows are ---------- */

/* All paths have their say; the place most lead to wins, the shorter path when it is a draw. */
static void vote(row_t *r) {
    uint64_t a[PATHS];
    int most = 0;
    uint64_t won = 0;
    for (int i = 0; i < r->npaths; i++) {
        a[i] = ptr_walk(r->pid, &r->paths[i]);
        if (a[i] && !mem_ok(r->pid, a[i], (size_t)r->len, 1)) a[i] = 0;
    }
    for (int i = 0; i < r->npaths; i++) {
        if (!a[i]) continue;
        int n = 0;
        for (int k = 0; k < r->npaths; k++) n += a[k] == a[i];
        if (n > most) { most = n; won = a[i]; r->best = r->paths[i]; }
    }
    if (!most && r->npaths) r->best = r->paths[0];
    r->addr = won;
    r->agree = most;
}

/* ---------- values ---------- */

#define REFUSED (-2)

/* ?? in bytes leaves that byte as it is. */
static int poke(const row_t *r, const val_t *v) {
    uint8_t b[VAL_MAX], is[VAL_MAX];
    if (!r->addr || !mem_ok(r->pid, r->addr, (size_t)v->len, 1) || sys_read(r->pid, r->addr, is, (size_t)v->len) != (size_t)v->len) return -1;
    memcpy(b, v->b, (size_t)v->len);
    if (v->type == T_BYTES) for (int i = 0; i < v->len; i++) if (!v->mask[i]) b[i] = is[i];
    if (!memcmp(b, is, (size_t)v->len)) return 0;
    return sys_write(r->pid, r->addr, b, (size_t)v->len) == (size_t)v->len ? 0 : REFUSED;
}

static void *hold(void *arg) {
    (void)arg;
    for (unsigned turn = 1;; turn++) {
        usleep(50 * 1000);
        pthread_mutex_lock(&lock);
        sys_write_together(1);
        for (int i = 0; i < count; i++) {
            row_t *r = &rows[i];
            if (r->paths && (turn + (unsigned)i) % 60 == 0) vote(r);
            if (!r->hold) continue;
            /* A new level can move it. Nothing is written until all paths were asked again. */
            if (r->paths && r->addr && ptr_walk(r->pid, &r->best) != r->addr) { vote(r); continue; }
            r->bad = poke(r, &r->v) != 0;
        }
        sys_write_together(0);
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

void table_run(void) {
    char p[256];
    pthread_t t;
    snprintf(p, sizeof p, "%s/saved", SYS_DATA_DIR);
    mkdir(p, 0755);
    if (pthread_create(&t, NULL, hold, NULL) != 0) app_log("table: values can't be held");
    else pthread_detach(t);
}

void table_open(int pid, const char *title, const char *name, const char *ver) {
    pthread_mutex_lock(&lock);
    snprintf(key, sizeof key, "%s", *title ? title : name);
    for (char *c = key; *c; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-')) *c = '_';
    snprintf(version, sizeof version, "%s", ver);
    *said = 0;
    load(pid);
    for (int i = 0; i < count; i++) vote(&rows[i]);
    pthread_mutex_unlock(&lock);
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
        for (char *c = r->label; *c; c++) if ((unsigned char)*c < ' ') *c = ' ';
    }
    pthread_mutex_unlock(&lock);
    return id;
}

int table_add_path(int pid, const path_t *p, int type, int len, const char *label) {
    if (type_size(type)) len = type_size(type);
    path_t *paths = len < 1 || len > VAL_MAX ? NULL : calloc(PATHS, sizeof *paths);
    if (!paths) return -1;
    pthread_mutex_lock(&lock);
    if (count == ROWS) { pthread_mutex_unlock(&lock); free(paths); return -1; }
    row_t *r = &rows[count++];
    memset(r, 0, sizeof *r);
    int id = r->id = ++last_id;
    r->pid = pid;
    r->type = type;
    r->len = len;
    r->paths = paths;
    r->npaths = 1;
    r->paths[0] = *p;
    snprintf(r->version, sizeof r->version, "%s", version);
    snprintf(r->label, sizeof r->label, "%s", label);
    for (char *c = r->label; *c; c++) if ((unsigned char)*c < ' ') *c = ' ';
    vote(r);
    for (int i = 0; r->addr && i < count - 1; i++) if (rows[i].paths && rows[i].addr == r->addr && rows[i].type == type && rows[i].len == len) { /* there already */
        id = rows[i].id;
        remove_row(r);
        break;
    }
    store();
    pthread_mutex_unlock(&lock);
    return id;
}

/* What lies beside a value in the same object is reached the same way, only the last distance
 * is another. All ways are taken over, so the new row is as good as the old one. */
int table_near(int id, int d, int type, int len, const char *label) {
    if (type_size(type)) len = type_size(type);
    if (len < 1 || len > VAL_MAX) return -1;
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    uint64_t a = r && r->addr ? r->addr + (uint64_t)(int64_t)d : 0;
    int pid = r ? r->pid : 0, saved = r && r->paths, out = -1;
    if (a && saved && mem_ok(pid, a, (size_t)len, 1)) {
        for (int i = 0; i < count; i++) if (rows[i].paths && rows[i].addr == a && rows[i].type == type && rows[i].len == len) out = rows[i].id;
        path_t *paths = out < 0 && count < ROWS ? malloc(PATHS * sizeof *paths) : NULL;
        if (paths) {
            memcpy(paths, r->paths, PATHS * sizeof *paths);
            for (int i = 0; i < r->npaths; i++) { if (paths[i].n) paths[i].off[paths[i].n - 1] += d; else paths[i].base += (uint64_t)(int64_t)d; }
            int n = r->npaths;
            r = &rows[count++];
            memset(r, 0, sizeof *r);
            out = r->id = ++last_id;
            r->pid = pid;
            r->type = type;
            r->len = len;
            r->paths = paths;
            r->npaths = n;
            snprintf(r->version, sizeof r->version, "%s", version);
            snprintf(r->label, sizeof r->label, "%s", label);
            for (char *c = r->label; *c; c++) if ((unsigned char)*c < ' ') *c = ' ';
            vote(r);
            store();
        }
    }
    pthread_mutex_unlock(&lock);
    return a && !saved ? table_add(pid, a, type, len, label) : out;
}

int table_where(int id, uint64_t *addr, path_t *way, int *saved) {
    pthread_mutex_lock(&lock);
    const row_t *r = find(id);
    if (r) { *addr = r->addr; *way = r->best; *saved = r->paths != NULL; }
    pthread_mutex_unlock(&lock);
    return r ? 0 : -1;
}

int table_set(int id, const char *s, char *err, size_t cap) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    val_t v;
    int rc = -1, p;
    if (!r) snprintf(err, cap, "it isn't in the list any more");
    else if (val_parse(r->type, s, &v)) snprintf(err, cap, "that value doesn't fit the type");
    else if (v.len > r->len && !type_size(r->type)) snprintf(err, cap, "at most %d bytes fit here", r->len);
    else if ((p = poke(r, &v))) snprintf(err, cap, p == REFUSED ? "the console refused to write; the Log says why" : "there is no data that can be changed at this address now");
    else {
        rc = 0;
        if (type_size(r->type)) { r->v = v; r->has_v = 1; if (r->paths) store(); }
        else if (r->hold) r->v = v;
        app_log("write: %llx = %s (%s)", (unsigned long long)r->addr, s, TYPE_NAMES[r->type]);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

/* With the lock held. As it is now, or (again) at the value from last time. */
static int hold_row(row_t *r, int again) {
    if (!r->addr || !mem_ok(r->pid, r->addr, (size_t)r->len, 1)) return -1;
    if (!again) {
        memset(&r->v, 0, sizeof r->v);
        r->v.type = r->type;
        r->v.len = r->len;
        memset(r->v.mask, 0xff, sizeof r->v.mask);
        if (sys_read(r->pid, r->addr, r->v.b, (size_t)r->len) != (size_t)r->len) return -1;
        r->has_v = 1;
    }
    r->hold = 1;
    r->bad = 0;
    return 0;
}

int table_hold(int id, int on) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    int rc = -1;
    if (r && !on) { r->hold = r->bad = 0; rc = 0; }
    else if (r && (rc = hold_row(r, 0)) == 0 && r->paths) store();
    pthread_mutex_unlock(&lock);
    return rc;
}

/* Every saved row at its saved value. Returns how many, or -1 when there are none. */
int table_hold_saved(void) {
    pthread_mutex_lock(&lock);
    int n = 0, could = 0;
    for (int i = 0; i < count; i++) if (rows[i].paths && rows[i].has_v) { could++; n += hold_row(&rows[i], 1) == 0; }
    pthread_mutex_unlock(&lock);
    return could && !n ? -1 : n;
}

int table_label(int id, const char *label) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    if (r) {
        snprintf(r->label, sizeof r->label, "%s", label);
        for (char *c = r->label; *c; c++) if ((unsigned char)*c < ' ') *c = ' ';
        if (r->paths) store();
    }
    pthread_mutex_unlock(&lock);
    return r ? 0 : -1;
}

int table_del(int id) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    int saved = r && r->paths;
    if (r) remove_row(r);
    if (saved) store();
    pthread_mutex_unlock(&lock);
    return r ? 0 : -1;
}

void table_clear(void) { /* what is saved stays in its file */
    pthread_mutex_lock(&lock);
    while (count) remove_row(&rows[count - 1]);
    *key = 0;
    pthread_mutex_unlock(&lock);
}

/* ---------- saving ---------- */

static void searched(int id, path_t *p, int n, const char *err) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    path_t *mine = !err && r ? malloc(PATHS * sizeof *mine) : NULL;
    if (err) snprintf(said, sizeof said, "Not saved: %s", err);
    else if (mine) {
        memset(mine, 0, PATHS * sizeof *mine);
        memcpy(mine, p, (size_t)n * sizeof *p);
        free(r->paths);
        r->paths = mine;
        r->npaths = n;
        snprintf(r->version, sizeof r->version, "%s", version);
        if (!r->has_v && sys_read(r->pid, r->addr, r->v.b, (size_t)r->len) == (size_t)r->len) { r->v.type = r->type; r->v.len = r->len; memset(r->v.mask, 0xff, sizeof r->v.mask); r->has_v = 1; }
        vote(r);
        if (store() != 0) snprintf(said, sizeof said, "Not saved: the console's disk can't be written to");
        else snprintf(said, sizeof said, n == 1 ? "Saved, with one way to it. Whether it is right shows the next time." : "Saved, with %d ways to it. Which of them are right shows the next time.", n);
    }
    pthread_mutex_unlock(&lock);
}

int table_save(int id, int pause, char *err, size_t cap) {
    pthread_mutex_lock(&lock);
    row_t *r = find(id);
    int pid = r ? r->pid : 0;
    uint64_t a = r ? r->addr : 0;
    *said = 0;
    pthread_mutex_unlock(&lock);
    if (!a) { snprintf(err, cap, "there is no value at this place now"); return -1; }
    if (ptr_start(pid, a, pause, id, searched)) { snprintf(err, cap, "another one is being saved"); return -1; }
    return 0;
}

/* The kept row `now` is what the saved row `id` should have led to. Returns 0 when some of its
 * paths do; 1 when none does and a new search has begun. */
int table_same(int id, int now, int pause, char *err, size_t cap) {
    pthread_mutex_lock(&lock);
    row_t *s = find(id), *k = find(now);
    if (!s || !k || s == k || !s->paths || k->paths || s->type != k->type || !k->addr) {
        pthread_mutex_unlock(&lock);
        snprintf(err, cap, "these two can't be the same");
        return -1;
    }
    uint64_t a = k->addr;
    int n = 0;
    for (int i = 0; i < s->npaths; i++) if (ptr_walk(s->pid, &s->paths[i]) == a) s->paths[n++] = s->paths[i];
    app_log("saved: %d of %d paths of “%s” were right", n, s->npaths, s->label);
    s->hold = 0;
    s->addr = a;
    if (n) {
        s->npaths = n;
        snprintf(s->version, sizeof s->version, "%s", version);
        vote(s);
        store();
        snprintf(said, sizeof said, "Saved: %d of its ways to it stay, the wrong ones are gone", n);
    }
    remove_row(find(now)); /* s may move, so it isn't used below */
    int pid = find(id)->pid;
    pthread_mutex_unlock(&lock);
    if (n) return 0;
    if (ptr_start(pid, a, pause, id, searched)) { snprintf(err, cap, "another one is being saved"); return -1; }
    return 1;
}

char *table_json(size_t *len) {
    size_t cap = ROWS * 1700 + 1000, at = 0;
    char *out = malloc(cap), ps[200], js[420];
    if (!out) return NULL;
    ptr_state(ps, sizeof ps);
    pthread_mutex_lock(&lock);
    json_str(js, sizeof js, said);
    at += (size_t)snprintf(out, cap, "{\"search\":%s,\"said\":\"%s\",\"version\":\"%s\",\"rows\":[", ps, js, version);
    for (int i = 0; i < count; i++) {
        row_t *r = &rows[i];
        uint8_t b[VAL_MAX];
        char v[VAL_MAX * 3 + 8] = "", w[VAL_MAX * 3 + 8] = "", jv[VAL_MAX * 6 + 8], jw[VAL_MAX * 6 + 8], jl[400];
        int there = r->addr && sys_read(r->pid, r->addr, b, (size_t)r->len) == (size_t)r->len;
        if (there) val_print(r->type, b, r->len, v, sizeof v);
        if (r->has_v) val_print(r->type, r->v.b, r->len, w, sizeof w);
        json_str(jv, sizeof jv, v);
        json_str(jw, sizeof jw, w);
        json_str(jl, sizeof jl, r->label);
        char way[160] = "";
        if (r->paths) path_text(&r->best, way, sizeof way); else mod_text(r->pid, r->addr, way, sizeof way);
        at += (size_t)snprintf(out + at, cap - at, "%s{\"id\":%d,\"a\":\"%llx\",\"type\":\"%s\",\"label\":\"%s\",\"hold\":%s,\"bad\":%s,\"now\":%s%s%s,\"saved\":%d,\"agree\":%d,\"steps\":%d,\"way\":\"%s\",\"last\":\"%s\",\"version\":\"%s\"}", i ? "," : "",
                               r->id, (unsigned long long)r->addr, TYPE_NAMES[r->type], jl, r->hold ? "true" : "false", r->bad ? "true" : "false",
                               there ? "\"" : "", there ? jv : "null", there ? "\"" : "", r->paths ? r->npaths : 0, r->agree, r->best.n, way, jw, r->version);
    }
    at += (size_t)snprintf(out + at, cap - at, "]}");
    pthread_mutex_unlock(&lock);
    *len = at;
    return out;
}
