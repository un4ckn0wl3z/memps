/* Places to go back to: what the game keeps of where the player is, as it was when he saved it.
 *
 * Every game needs a recipe for it: where that is (a way over pointers, and how many bytes), and how to go. With no
 * code the bytes are simply written back. Many games don't stand for that, as their physics know better where
 * somebody is. There the recipe has code of its own, run by the game's own thread, which calls what the game calls to
 * put somebody elsewhere: rdi has the saved bytes, rsi where eboot.bin begins, and it answers 1 when it is done. */
#include "app.h"
#include "asm.h"
#include "menu.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MANY 64
typedef struct { int id; char name[48]; uint8_t b[PLACE_MAX]; } spot_t;
typedef struct {
    int     there;
    char    way[200], name[100], version[17];
    int     size, ncode;
    uint8_t code[PLACE_CODE];
    int     xyz, grid, cell;    /* for the eye only. xyz: where the three numbers (float) are, or -1; grid: two numbers of 2 bytes, for x and y in cells, or -1 */
} recipe_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, going = PTHREAD_MUTEX_INITIALIZER;
static recipe_t r, next;  /* next: proposed by an AI or out of somebody's file, and the user hasn't said yes yet. Not kept on the disk */
static char    *next_spots; /* places that came with it: a line for each, its bytes and its name */
static spot_t   spot[MANY];
static int      count, last, pid, back_there;
static uint8_t  back[PLACE_MAX];
static char     key[40], version[17];

/* ---------- the file ---------- */

static void hex(char *out, const uint8_t *b, int n) { *out = 0; for (int i = 0; i < n; i++) snprintf(out + i * 2, 3, "%02x", b[i]); }
static int unhex(const char *s, uint8_t *b, int cap) {
    int n = 0;
    for (; *s; s += 2, n++) { unsigned v; if (n == cap || !s[1] || sscanf(s, "%2x", &v) != 1) return -1; b[n] = (uint8_t)v; }
    return n;
}
static void clean(char *out, size_t cap, const char *s) { snprintf(out, cap, "%s", s); for (char *c = out; *c; c++) if ((unsigned char)*c < ' ') *c = ' '; }
static void file_of(char *out, size_t cap) { snprintf(out, cap, "%s/saved/%s.places", SYS_DATA_DIR, key); }

static void store(void) { /* a trainer, too: what was saved in the menu should be there tomorrow */
    char f1[256], f2[264], h[2 * (PLACE_MAX > PLACE_CODE ? PLACE_MAX : PLACE_CODE) + 1];
    if (!*key) return;
    file_of(f1, sizeof f1);
    if (!r.there) { unlink(f1); return; }
    snprintf(f2, sizeof f2, "%s/saved", SYS_DATA_DIR);
    mkdir(f2, 0755);
    snprintf(f2, sizeof f2, "%s.new", f1);
    FILE *f = fopen(f2, "w");
    if (!f) { app_log("places: %s can't be written", f2); return; }
    hex(h, r.code, r.ncode);
    fprintf(f, "recipe\t%s\t%d\t%s\t0\t%d\t%d\t%d\t%s\t%s\n", r.way, r.size, *r.version ? r.version : "-", r.xyz, r.grid, r.cell, *h ? h : "-", r.name);
    for (int i = 0; i < count; i++) { hex(h, spot[i].b, r.size); fprintf(f, "place\t%s\t%s\n", h, spot[i].name); }
    int bad = ferror(f);
    if (fclose(f) != 0 || bad || rename(f2, f1) != 0) { unlink(f2); app_log("places: could not be saved"); }
}

static void load(void) {
    char f1[256], *l = malloc(4096);
    file_of(f1, sizeof f1);
    FILE *f = fopen(f1, "r");
    while (f && l && fgets(l, 4096, f)) {
        l[strcspn(l, "\r\n")] = 0;
        char *v[10] = { l }, *s = l;
        int n = 1;
        while (n < 10 && (s = strchr(s, '\t'))) { *s++ = 0; v[n++] = s; }
        if (n == 10 && !strcmp(v[0], "recipe") && !atoi(v[4])) { /* beta.1 kept proposals, too */
            recipe_t x = { .there = 1, .size = atoi(v[2]), .xyz = atoi(v[5]), .grid = atoi(v[6]), .cell = atoi(v[7]) };
            clean(x.way, sizeof x.way, v[1]);
            clean(x.name, sizeof x.name, v[9]);
            if (strcmp(v[3], "-")) snprintf(x.version, sizeof x.version, "%s", v[3]);
            x.ncode = strcmp(v[8], "-") ? unhex(v[8], x.code, PLACE_CODE) : 0;
            if (x.size > 0 && x.size <= PLACE_MAX && x.ncode >= 0 && (x.xyz < 0 || x.xyz <= x.size - 12) && (x.grid < 0 || x.grid <= x.size - 4)) r = x;
        } else if (n >= 3 && !strcmp(v[0], "place") && r.there && count < MANY) {
            spot_t *p = &spot[count];
            memset(p, 0, sizeof *p);
            if (unhex(v[1], p->b, PLACE_MAX) != r.size) continue;
            clean(p->name, sizeof p->name, v[2]);
            p->id = ++last;
            count++;
        }
    }
    if (f) fclose(f);
    free(l);
}

static void drop_next(void) { memset(&next, 0, sizeof next); free(next_spots); next_spots = NULL; }

void places_open(int p, const char *title_id, const char *name, const char *ver) {
    pthread_mutex_lock(&lock);
    memset(&r, 0, sizeof r);
    drop_next();
    count = back_there = 0;
    pid = p;
    snprintf(key, sizeof key, "%s", *title_id ? title_id : name);
    for (char *c = key; *c; c++) if (*c == '/' || *c == '.') *c = '_';
    snprintf(version, sizeof version, "%s", ver ? ver : "");
    load();
    if (r.there) app_log("places: %d for %s", count, key);
    pthread_mutex_unlock(&lock);
}
void places_close(void) {
    pthread_mutex_lock(&going); /* somebody may be on his way */
    pthread_mutex_lock(&lock);
    memset(&r, 0, sizeof r);
    drop_next();
    count = pid = back_there = 0;
    *key = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&going);
}

/* ---------- where ---------- */

/* With the lock. 0 and the bytes, or -1 and why. */
static int now_at(uint64_t *at, uint8_t *b, char *err, size_t cap) {
    path_t w;
    if (!pid) { snprintf(err, cap, "choose a game first"); return -1; }
    if (!r.there) { snprintf(err, cap, "memps doesn't know yet how this game keeps where you are"); return -1; }
    if (strcmp(r.version, version)) { snprintf(err, cap, "this was made for version %s of the game, and this is %s", *r.version ? r.version : "?", *version ? version : "?"); return -1; }
    int k = addr_parse(r.way, at, &w);
    if (k == 2) *at = ptr_walk(pid, &w);
    if (k < 1 || !*at || sys_read(pid, *at, b, (size_t)r.size) != (size_t)r.size) { snprintf(err, cap, "you can't be found in the game just now. Are you playing?"); return -1; }
    return 0;
}

static int xyz_of(const uint8_t *b, double out[3]) {
    float f[3];
    int16_t g[2] = { 0, 0 };
    if (r.xyz < 0) return -1;
    memcpy(f, b + r.xyz, 12);
    if (r.grid >= 0) memcpy(g, b + r.grid, 4);
    for (int i = 0; i < 3; i++) { out[i] = (double)f[i] + (i < 2 ? (double)g[i] * r.cell : 0); if (!(fabs(out[i]) < 1e12)) return -1; /* also when it isn't a number */ }
    return 0;
}

/* ---------- what can be done ---------- */

/* With the lock. The places stay if they are still of use: the same bytes of the same thing. */
static void take(const recipe_t *x) {
    if (r.size != x->size || strcmp(r.way, x->way)) count = back_there = 0;
    r = *x;
    store();
    app_log("places: %s, %d bytes, %s", r.way, r.size, r.ncode ? "the game's own code goes there" : "written back");
}

/* code: assembly or, with raw, bytes in hex. asked: the user has to agree first; spots: what comes with it then. */
int places_recipe(const char *way, int size, const char *code, int raw, int xyz, int grid, int cell, const char *name, const char *ver, int asked, const char *spots, char *err, size_t cap) {
    recipe_t x = { .there = 1, .size = size, .xyz = xyz, .grid = grid, .cell = cell };
    uint64_t a;
    path_t w;
    pthread_mutex_lock(&lock);
    int p = pid, rc = -1;
    pthread_mutex_unlock(&lock);
    if (!p) { snprintf(err, cap, "choose a game first"); return -1; }
    if (size < 4 || size > PLACE_MAX) { snprintf(err, cap, "it can be 4 to %d bytes", PLACE_MAX); return -1; }
    if ((xyz >= 0 && xyz > size - 12) || (grid >= 0 && grid > size - 4) || (grid >= 0 && cell < 1)) { snprintf(err, cap, "the numbers to show have to be within the %d bytes", size); return -1; }
    if (strlen(way) >= sizeof x.way || addr_parse(way, &a, &w) < 1) { snprintf(err, cap, "that isn't a way to a place in the game"); return -1; }
    clean(x.way, sizeof x.way, way);
    clean(x.name, sizeof x.name, name);
    if (*code && raw) { if ((x.ncode = unhex(code, x.code, PLACE_CODE)) < 1) { snprintf(err, cap, "these bytes can't be read"); return -1; } }
    else if (*code) {
        asm_t *i = calloc(ASM_MAX, sizeof *i);
        int n = i ? asm_text(p, code, i, err, cap) : -1;
        for (int k = 0; k < n; k++) if (i[k].fix >= 0 && i[k].to < 0) { snprintf(err, cap, "line %d: this code runs far from the game's, so take places from rsi, where eboot.bin begins: lea rax, [rsi+1A2B30], then call rax", i[k].line); n = -1; }
        free(i);
        if (n < 0 || (x.ncode = asm_at(p, mod_base(p, "eboot.bin"), code, x.code, PLACE_CODE, err, cap)) < 0) return -1;
    }
    pthread_mutex_lock(&lock);
    snprintf(x.version, sizeof x.version, "%s", ver ? ver : version);
    if (p != pid) snprintf(err, cap, "another game was chosen meanwhile");
    else if (asked) { drop_next(); next = x; next_spots = spots && *spots ? strdup(spots) : NULL; rc = 0; }
    else { take(&x); rc = 0; }
    pthread_mutex_unlock(&lock);
    return rc;
}
static int place_add(const char *name, const uint8_t *b);
int places_use(void) {
    pthread_mutex_lock(&lock);
    int rc = next.there ? 0 : -1;
    if (!rc) {
        uint8_t b[PLACE_MAX];
        take(&next);
        for (char *l = next_spots, *e; l && *l; l = e) {
            char *t = strchr(l, ' ');
            e = l + strcspn(l, "\n");
            if (*e) *e++ = 0;
            if (!t || t > e) continue;
            *t++ = 0;
            int there = unhex(l, b, PLACE_MAX) != r.size || !*t;
            for (int i = 0; i < count && !there; i++) there = !strcmp(spot[i].name, t) && !memcmp(spot[i].b, b, (size_t)r.size);
            if (!there && count < MANY) place_add(t, b);
        }
        store();
        drop_next();
    }
    pthread_mutex_unlock(&lock);
    return rc;
}
void places_no(void) { pthread_mutex_lock(&lock); drop_next(); pthread_mutex_unlock(&lock); }
void places_forget(void) { pthread_mutex_lock(&lock); drop_next(); memset(&r, 0, sizeof r); count = back_there = 0; store(); pthread_mutex_unlock(&lock); }

static int place_add(const char *name, const uint8_t *b) {
    spot_t *s = &spot[count++];
    memset(s, 0, sizeof *s);
    s->id = ++last;
    memcpy(s->b, b, (size_t)r.size);
    clean(s->name, sizeof s->name, name);
    return s->id;
}

/* Its id, or -1. bytes: one from elsewhere, instead of where the player is now. */
int places_save(const char *name, const char *bytes, char *err, size_t cap) {
    uint8_t b[PLACE_MAX];
    uint64_t at;
    int id = -1;
    pthread_mutex_lock(&lock);
    if (count == MANY) snprintf(err, cap, "there are %d already; delete one first", MANY);
    else if (bytes && (!r.there || unhex(bytes, b, PLACE_MAX) != r.size)) snprintf(err, cap, "this place can't be read");
    else if (bytes || now_at(&at, b, err, cap) == 0) {
        id = place_add(name, b);
        spot_t *s = &spot[count - 1];
        if (!*name) for (int n = 1, again = 1; again; n++) { /* the first number that is free */
            snprintf(s->name, sizeof s->name, "Place %d", n);
            again = 0;
            for (int i = 0; i < count - 1; i++) again |= !strcmp(spot[i].name, s->name);
        }
        store();
        app_log("places: saved %s", s->name);
    }
    pthread_mutex_unlock(&lock);
    return id;
}

/* id 0: back to where he was before the last time. */
int places_go(int id, char *err, size_t cap) {
    uint8_t b[PLACE_MAX], was[PLACE_MAX];
    recipe_t x;
    uint64_t at;
    char name[48] = "back";
    int rc = -1, found = 0;
    /* Not waited for: the menu asks from the very thread that would do it for the page. */
    if (pthread_mutex_trylock(&going)) { snprintf(err, cap, "one jump at a time"); return -1; }
    pthread_mutex_lock(&lock);
    int p = pid;
    if (!id && back_there) { memcpy(b, back, sizeof b); found = 1; }
    for (int i = 0; id && i < count; i++) if (spot[i].id == id) { memcpy(b, spot[i].b, sizeof b); snprintf(name, sizeof name, "%s", spot[i].name); found = 1; }
    x = r;
    if (!found) snprintf(err, cap, id ? "this place isn't there any more" : "you haven't gone anywhere yet");
    else rc = now_at(&at, was, err, cap);
    pthread_mutex_unlock(&lock);
    if (rc == 0 && x.ncode) rc = overlay_run(x.code, x.ncode, b, x.size, mod_base(p, "eboot.bin"), err, cap);
    else if (rc == 0) /* more than once, in case the game writes its own number in between */
        for (int i = 0; i < 6; i++) {
            if (sys_write(p, at, b, (size_t)x.size) != (size_t)x.size) { snprintf(err, cap, "it couldn't be written"); rc = -1; break; }
            usleep(16 * 1000);
        }
    if (rc == 0) {
        pthread_mutex_lock(&lock);
        if (p == pid) { memcpy(back, was, sizeof back); back_there = 1; }
        pthread_mutex_unlock(&lock);
    }
    app_log("places: %s%s%s", name, rc ? ": " : ", gone", rc ? err : "");
    pthread_mutex_unlock(&going);
    return rc;
}

int places_name(int id, const char *name) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count; i++) if (spot[i].id == id && *name) { clean(spot[i].name, sizeof spot[i].name, name); store(); rc = 0; }
    pthread_mutex_unlock(&lock);
    return rc;
}
int places_del(int id) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count && rc; i++) if (spot[i].id == id) { memmove(&spot[i], &spot[i + 1], (size_t)(--count - i) * sizeof *spot); store(); rc = 0; }
    pthread_mutex_unlock(&lock);
    return rc;
}

/* ---------- to look at ---------- */

char *places_json(size_t *len) {
    char *out = malloc(MANY * 900 + 8192), a[420], b[420], h[2 * PLACE_MAX + 1], err[200] = "";
    uint8_t now[PLACE_MAX];
    uint64_t at;
    double v[3];
    if (!out) return NULL;
    pthread_mutex_lock(&lock);
    char *c = malloc(2 * PLACE_CODE + 1);
    if (!c) { pthread_mutex_unlock(&lock); free(out); return NULL; }
    int is = now_at(&at, now, err, sizeof err) == 0;
    size_t n = 0;
    for (int k = 0; k < 2; k++) {
        const recipe_t *q = k ? &next : &r;
        n += (size_t)sprintf(out + n, k ? ",\"proposed\":" : "{\"recipe\":");
        hex(c, q->code, q->ncode);
        json_str(a, sizeof a, q->way);
        json_str(b, sizeof b, q->name);
        if (q->there) n += (size_t)sprintf(out + n, "{\"way\":\"%s\",\"size\":%d,\"code\":\"%s\",\"xyz\":%d,\"grid\":%d,\"cell\":%d,\"name\":\"%s\",\"version\":\"%s\"}", a, q->size, c, q->xyz, q->grid, q->cell, b, q->version);
        else n += (size_t)sprintf(out + n, "null");
    }
    json_str(a, sizeof a, err);
    n += (size_t)sprintf(out + n, ",\"why\":\"%s\",\"back\":%s,\"now\":", a, back_there ? "true" : "false");
    if (is && !xyz_of(now, v)) n += (size_t)sprintf(out + n, "[%.2f,%.2f,%.2f]", v[0], v[1], v[2]); else n += (size_t)sprintf(out + n, "null");
    n += (size_t)sprintf(out + n, ",\"places\":[");
    for (int i = 0; i < count; i++) {
        json_str(a, sizeof a, spot[i].name);
        hex(h, spot[i].b, r.size);
        n += (size_t)sprintf(out + n, "%s{\"id\":%d,\"name\":\"%s\",\"bytes\":\"%s\",\"at\":", i ? "," : "", spot[i].id, a, h);
        if (!xyz_of(spot[i].b, v)) n += (size_t)sprintf(out + n, "[%.2f,%.2f,%.2f]}", v[0], v[1], v[2]); else n += (size_t)sprintf(out + n, "null}");
    }
    n += (size_t)sprintf(out + n, "]}");
    pthread_mutex_unlock(&lock);
    free(c);
    *len = n;
    return out;
}

static void far(const uint8_t *b, const uint8_t *now, char *out, size_t cap) {
    double v[3], w[3];
    *out = 0;
    if (!now || xyz_of(b, v) || xyz_of(now, w)) return;
    double d = sqrt((v[0] - w[0]) * (v[0] - w[0]) + (v[1] - w[1]) * (v[1] - w[1]) + (v[2] - w[2]) * (v[2] - w[2]));
    if (d < 1e9) snprintf(out, cap, d < 2 ? "Here" : "%.0f away", d);
}

/* In the menu: save, back, and each place. */
int places_items(menu_item_t *out, int max) {
    uint8_t b[PLACE_MAX];
    uint64_t at;
    char err[100];
    int n = 0;
    pthread_mutex_lock(&lock);
    if (r.there && max > MANY + 2) {
        int is = now_at(&at, b, err, sizeof err) == 0;
        out[n++] = (menu_item_t){ .page = MENU_PLACE, .id = -1, .able = is && count < MANY, .button = 1, .name = "Save this place" };
        snprintf(out[n - 1].note, sizeof out->note, "%.110s", is ? "Where you stand now" : err);
        if (back_there) { out[n++] = (menu_item_t){ .page = MENU_PLACE, .id = 0, .able = is, .button = 1, .name = "Go back" }; snprintf(out[n - 1].note, sizeof out->note, "To where you were before the last jump"); }
        for (int i = 0; i < count; i++) {
            out[n] = (menu_item_t){ .page = MENU_PLACE, .id = spot[i].id, .able = is, .button = 1, .drop = 1 };
            snprintf(out[n].name, sizeof out->name, "%s", spot[i].name);
            far(spot[i].b, is ? b : NULL, out[n].note, sizeof out->note);
            n++;
        }
    }
    pthread_mutex_unlock(&lock);
    return n;
}
int places_press(int id, char *err, size_t cap) { return id < 0 ? (places_save("", NULL, err, cap) < 0 ? -1 : 0) : places_go(id, err, cap); }
