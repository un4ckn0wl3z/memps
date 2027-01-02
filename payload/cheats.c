/* Cheats as other tools for these consoles share them (.json, .shn, .mc4). The page reads the files, whatever
 * their format, and sends each cheat here: a name, and lines with a place in the game, the bytes for on, and
 * the bytes that the author found there.
 *
 * Usually such bytes are written without looking. Here nothing is written before every line of a cheat has
 * been compared with what is in the game: in code, what the author found has to be there, or, for code of his
 * own, nothing. A number may be anything, so there the game and its version have to be the right ones. What was
 * there is kept and put back when the cheat is switched off, and not what the file says. */
#include "app.h"
#include "code.h"

#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MANY  1000
#define LINES 400
#define BYTES (24 * 1024) /* in one line */
#define FREED 1000

typedef struct {
    uint64_t off;            /* in the module, or the address itself */
    int      whole, area;    /* 1: the address itself. 1: the file counts from an area of memory, which one isn't known */
    int      n, noff;        /* bytes for on, and bytes that were there; 0: the file doesn't say */
    uint8_t *on, *was_said, *was; /* the last one: what was really there */
    int      mine, cave;     /* written by this cheat. Into empty code: stays when it is switched off */
} line_t;
typedef struct {
    int    id, on, button, n;
    char   file[128], made[20], title[12], module[40], name[200], note[300], needs[200];
    line_t l[];
} cheat_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static cheat_t *c[MANY];
static int      count, last_id, pid;
static char     key[40], title[12], version[20];
static struct { uint64_t a; size_t n; } freed[FREED]; /* code of cheats that are off again. A thread may still be in it, so it stays */
static int      nfreed;

/* ---------- reading what the page sends ---------- */

static void clean(char *out, size_t cap, const char *s) {
    snprintf(out, cap, "%s", s);
    size_t n = strlen(out);
    if (strlen(s) >= cap) { while (n && ((unsigned char)out[n - 1] & 0xc0) == 0x80) n--; if (n) n--; out[n] = 0; } /* no half letters */
    for (char *p = out; *p; p++) if ((unsigned char)*p < ' ') *p = ' ';
}

static uint8_t *unhex(const char *s, size_t n, int *len) {
    if (n % 2 || n / 2 > BYTES) return NULL;
    uint8_t *b = malloc(n / 2 + 1);
    for (size_t i = 0; b && i < n; i += 2) {
        unsigned v;
        if (!isxdigit((unsigned char)s[i]) || !isxdigit((unsigned char)s[i + 1]) || sscanf(s + i, "%2x", &v) != 1) { free(b); return NULL; }
        b[i / 2] = (uint8_t)v;
    }
    *len = (int)(n / 2);
    return b;
}

static void drop(cheat_t *x) {
    if (!x) return;
    for (int i = 0; i < x->n; i++) { free(x->l[i].on); free(x->l[i].was_said); free(x->l[i].was); }
    free(x);
}

/* Lines with commas between: offset, letters (w: the address itself, a: counted from an area), on, off or -. */
static cheat_t *parse(const char *lines, char *err, size_t cap) {
    int n = *lines != 0, bad = 0;
    for (const char *s = lines; *s; s++) n += *s == ',';
    if (!n || n > LINES) { snprintf(err, cap, n ? "it has too many lines" : "it has nothing to write"); return NULL; }
    cheat_t *x = calloc(1, sizeof *x + (size_t)n * sizeof(line_t));
    if (!x) { snprintf(err, cap, "out of memory"); return NULL; }
    for (const char *s = lines; !bad && x->n < n; x->n++) {
        line_t *l = &x->l[x->n];
        size_t a;
        char *end;
        l->off = strtoull(s, &end, 16);
        bad = end == s || end - s > 16 || *end != ' ';
        for (s = bad ? s : end + 1; !bad && *s && *s != ' '; s++) { if (*s == 'w') l->whole = 1; else if (*s == 'a') l->area = 1; else if (*s != '.') bad = 1; }
        if (bad || *s++ != ' ') { bad = 1; break; }
        a = strcspn(s, " ,");
        if (!a || s[a] != ' ' || !(l->on = unhex(s, a, &l->n))) { bad = 1; break; }
        s += a + 1;
        a = strcspn(s, ",");
        if (strncmp(s, "-", a ? a : 1) && !(l->was_said = unhex(s, a, &l->noff))) bad = 1;
        s += a;
        if (*s) s++;
    }
    if (bad) { x->n = n; drop(x); snprintf(err, cap, "its lines can't be read"); return NULL; }
    return x;
}

static char *lines_text(const cheat_t *x) {
    size_t size = 1, at = 0;
    for (int i = 0; i < x->n; i++) size += 40 + (size_t)(x->l[i].n + x->l[i].noff) * 2;
    char *out = malloc(size);
    for (int i = 0; out && i < x->n; i++) {
        const line_t *l = &x->l[i];
        at += (size_t)sprintf(out + at, "%s%llX %s%s. ", i ? "," : "", (unsigned long long)l->off, l->whole ? "w" : "", l->area ? "a" : "");
        for (int k = 0; k < l->n; k++) at += (size_t)sprintf(out + at, "%02X", l->on[k]);
        out[at++] = ' ';
        if (!l->noff) out[at++] = '-';
        for (int k = 0; k < l->noff; k++) at += (size_t)sprintf(out + at, "%02X", l->was_said[k]);
        out[at] = 0;
    }
    return out;
}

/* ---------- where things are ---------- */

/* 1.4 is 01.04, and 01.004.000 too. */
static int same_version(const char *a, const char *b) {
    if (!*a || !*b) return 0;
    while (*a || *b) {
        char *ea, *eb;
        if (*a && !isdigit((unsigned char)*a)) return 0;
        if (*b && !isdigit((unsigned char)*b)) return 0;
        unsigned long x = strtoul(a, &ea, 10), y = strtoul(b, &eb, 10);
        if (x != y) return 0;
        a = ea + (*ea == '.');
        b = eb + (*eb == '.');
        if (*ea && *ea != '.') return 0;
        if (*eb && *eb != '.') return 0;
    }
    return 1;
}
static int right_game(const cheat_t *x) { return *x->title && !strcasecmp(x->title, title) && same_version(x->made, version); }
static uint64_t where(const cheat_t *x, const line_t *l) {
    if (l->whole) return l->off;
    uint64_t b = mod_base(pid, x->module);
    return b ? b + l->off : 0;
}
static int is_code(uint64_t a, int n) { return code_in(pid, a) && code_in(pid, a + (uint64_t)n - 1); }
static int nothing(const uint8_t *b, int n) { for (int i = 0; i < n; i++) if (b[i] && b[i] != 0xcc) return 0; return 1; }

/* Another cheat that is on and has something there. *same: exactly the same line of it. */
static cheat_t *other(const cheat_t *x, uint64_t a, const line_t *l, line_t **same) {
    cheat_t *first = NULL;
    *same = NULL;
    for (int i = 0; i < count; i++) {
        if (c[i] == x || !c[i]->on) continue;
        for (int k = 0; k < c[i]->n; k++) {
            line_t *o = &c[i]->l[k];
            uint64_t b = where(c[i], o);
            if (!b || b >= a + (uint64_t)l->n || a >= b + (uint64_t)o->n) continue;
            if (b == a && o->n == l->n && !memcmp(o->on, l->on, (size_t)l->n)) { *same = o; return c[i]; }
            if (strcmp(c[i]->name, x->needs) || strcmp(c[i]->file, x->file)) first = c[i];
        }
    }
    return first;
}
static int all_freed(uint64_t a, int n) {
    for (int i = 0; i < nfreed; i++) if (a >= freed[i].a && a + (uint64_t)n <= freed[i].a + freed[i].n) return 1;
    return 0;
}

/* Does code of this cheat jump into a line of it that lies where no code can run? */
static int leads_astray(const cheat_t *x) {
    for (int i = 0; i < x->n; i++) {
        const line_t *l = &x->l[i];
        uint64_t a = where(x, l);
        for (int at = 0, len; at < l->n && is_code(a, l->n); at += len) {
            const uint8_t *b = l->on + at;
            int32_t d;
            if (!(len = code_length(b, (size_t)(l->n - at)))) break;
            if (!((len == 5 && (*b == 0xe9 || *b == 0xe8)) || (len == 6 && *b == 0x0f && (b[1] & 0xf0) == 0x80))) continue;
            memcpy(&d, b + len - 4, 4);
            uint64_t t = a + (uint64_t)at + (uint64_t)len + (uint64_t)(int64_t)d;
            for (int k = 0; k < x->n; k++) { uint64_t z = where(x, &x->l[k]); if (t >= z && t < z + (uint64_t)x->l[k].n && !code_in(pid, t)) return 1; }
        }
    }
    return 0;
}

static cheat_t *needed(const cheat_t *x) { /* the one it needs, or NULL */
    for (int i = 0; *x->needs && i < count; i++) if (c[i] != x && !strcmp(c[i]->name, x->needs) && !strcmp(c[i]->file, x->file)) return c[i];
    return NULL;
}

/* Can this cheat be switched on now? NULL, or why not. */
static const char *fits(const cheat_t *x, char *said, size_t cap) {
    uint8_t *is = malloc(BYTES);
    const char *why = NULL;
    int right = right_game(x);
    if (!is) return "out of memory";
    if (!mod_base(pid, x->module) && !x->l[0].whole) { snprintf(said, cap, "It is for %s, which isn't running", x->module); free(is); return said; }
    if (*x->needs) {
        const cheat_t *first = needed(x);
        if (!first || !first->on) { snprintf(said, cap, "Switch on “%s” first", x->needs); free(is); return said; }
    }
    for (int i = 0; i < x->n && !why; i++) {
        const line_t *l = &x->l[i];
        uint64_t a = where(x, l);
        line_t *same;
        const cheat_t *o = other(x, a, l, &same);
        if (same) continue;
        if (o) { snprintf(said, cap, "“%s” is on and changes the same place", o->name); why = said; break; }
        if (calls_at(a, a + (uint64_t)l->n)) { why = "memps is writing down who calls this place just now"; break; }
        int code = is_code(a, l->n);
        if (!code && !mem_ok(pid, a, (size_t)l->n, 0)) { why = nothing(l->was_said, l->noff) ? "It needs memory that the game doesn't have there" : "There is nothing of the game at one of its places. Is it for another version?"; break; }
        if (sys_read(pid, a, is, (size_t)l->n) != (size_t)l->n) { why = "The console guards this place"; break; }
        int k = l->noff < l->n ? l->noff : l->n;
        if (k && !memcmp(is, l->was_said, (size_t)k)) continue;
        if (!memcmp(is, l->on, (size_t)l->n)) continue;
        if (code && nothing(l->was_said, l->noff) && (nothing(is, l->n) || all_freed(a, l->n))) continue;
        if ((!code || !l->noff) && right && !l->area) continue;
        why = l->area ? "It counts from an area of memory that isn't known here" : right ? "Something else is at one of its places: another cheat, or the game isn't the version that it says. Try the file for another version" : "What it changes isn't in this version of the game";
    }
    if (!why && leads_astray(x)) why = "It puts code where the console doesn't run any";
    free(is);
    return why;
}

static int put(uint64_t a, const uint8_t *b, int n) {
    if (is_code(a, n)) return code_put(pid, a, b, n);
    if (mem_ok(pid, a, (size_t)n, 1) && sys_write(pid, a, b, (size_t)n) == (size_t)n) return 0;
    return sys_write_fixed(pid, a, b, (size_t)n) == (size_t)n ? 0 : -1; /* a constant */
}

/* Back to what was there. The jumps go first, and code in empty places stays. */
static int undo(cheat_t *x) {
    int bad = 0;
    for (int i = x->n - 1; i >= 0; i--) {
        line_t *l = &x->l[i], *same;
        uint64_t a = where(x, l);
        if (!l->mine) continue;
        cheat_t *o = other(x, a, l, &same);
        if (o && same) { uint8_t *t = same->was; same->was = l->was; l->was = t; same->mine = 1; same->cave = l->cave; } /* another one needs it still */
        else if (l->cave) { if (nfreed < FREED && !all_freed(a, l->n)) { freed[nfreed].a = a; freed[nfreed++].n = (size_t)l->n; } }
        else if (calls_at(a, a + (uint64_t)l->n) || put(a, l->was, l->n)) { bad++; continue; }
        l->mine = 0;
    }
    return bad ? -1 : 0;
}

static int turn(cheat_t *x, int on, char *err, size_t cap) {
    if (x->on == on) return 0;
    if (!on) {
        for (int i = 0; i < count; i++) if (c[i]->on && !strcmp(c[i]->needs, x->name) && !strcmp(c[i]->file, x->file) && turn(c[i], 0, err, cap)) return -1;
        if (undo(x)) { snprintf(err, cap, "it could not be taken back completely. Close the game before you go on"); return -1; }
        x->on = 0;
        app_log("cheat: off, %s", x->name);
        return 0;
    }
    char said[300];
    const char *why = fits(x, said, sizeof said);
    if (why) { snprintf(err, cap, "%s", why); return -1; }
    int bad = 0, code = 0;
    /* First what goes to empty places, then the jumps to it. */
    for (int round = 0; round < 2; round++) for (int i = 0; i < x->n && !bad; i++) {
        line_t *l = &x->l[i], *same;
        uint64_t a = where(x, l);
        if (!round) {
            l->mine = 0;
            uint8_t *t = realloc(l->was, (size_t)l->n);
            if (!t || (l->was = t, sys_read(pid, a, t, (size_t)l->n) != (size_t)l->n)) { bad = 1; break; }
            l->cave = is_code(a, l->n) && nothing(l->was_said, l->noff) && (nothing(t, l->n) || all_freed(a, l->n) || !memcmp(t, l->on, (size_t)l->n));
        }
        code |= is_code(a, l->n);
        if (l->cave == round || l->mine) continue;
        other(x, a, l, &same);
        if (same) continue;
        if (!memcmp(l->was, l->on, (size_t)l->n)) { /* there already, by another tool or from before: off is what the file says */
            if (l->noff != l->n) continue;
            memcpy(l->was, l->was_said, (size_t)l->n);
            l->mine = 1;
            continue;
        }
        l->mine = 1;
        bad = put(a, l->on, l->n) != 0;
        uint8_t *is = bad ? NULL : malloc((size_t)l->n);
        if (is && l->n <= 64 && is_code(a, l->n)) bad = sys_read(pid, a, is, (size_t)l->n) != (size_t)l->n || memcmp(is, l->on, (size_t)l->n);
        free(is);
    }
    if (bad) { undo(x); snprintf(err, cap, "the console didn't let it be changed; the Log says why"); return -1; }
    if (x->button && !code) { for (int i = 0; i < x->n; i++) x->l[i].mine = 0; app_log("cheat: done once, %s", x->name); return 0; }
    x->on = 1;
    app_log("cheat: on, %s, %d %s", x->name, x->n, x->n == 1 ? "place" : "places");
    return 0;
}

/* ---------- the list ---------- */

static void file_of(char *out, size_t cap) { snprintf(out, cap, "%s/saved/%s.cheats", SYS_DATA_DIR, key); }
static void store(void) {
    char f1[256], f2[264];
    if (!*key || TRAINER) return;
    file_of(f1, sizeof f1);
    if (!count) { unlink(f1); return; }
    snprintf(f2, sizeof f2, "%s.new", f1);
    FILE *f = fopen(f2, "w");
    int bad = !f;
    for (int i = 0; f && i < count; i++) {
        char *t = lines_text(c[i]);
        if (!t) { bad = 1; break; }
        fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%s\n", c[i]->file, c[i]->made, c[i]->title, c[i]->module, c[i]->name, c[i]->note, c[i]->needs, c[i]->button, t);
        free(t);
    }
    if (f) bad |= ferror(f);
    if ((f && fclose(f) != 0) || bad || rename(f2, f1) != 0) { unlink(f2); app_log("cheat: the list could not be saved"); }
}

static int same_lines(const cheat_t *a, const cheat_t *b) {
    if (a->n != b->n) return 0;
    for (int i = 0; i < a->n; i++) if (a->l[i].off != b->l[i].off || a->l[i].whole != b->l[i].whole || a->l[i].n != b->l[i].n || memcmp(a->l[i].on, b->l[i].on, (size_t)a->l[i].n)) return 0;
    return 1;
}

/* With the lock. The id, 0 when it is there already, or -1. */
static int add(const char *const v[8], const char *lines, char *err, size_t cap) {
    if (count == MANY) { snprintf(err, cap, "the list is full"); return -1; }
    cheat_t *x = parse(lines, err, cap);
    if (!x) return -1;
    clean(x->file, sizeof x->file, v[0]);
    clean(x->made, sizeof x->made, v[1]);
    clean(x->title, sizeof x->title, v[2]);
    clean(x->module, sizeof x->module, *v[3] ? v[3] : "eboot.bin");
    clean(x->name, sizeof x->name, v[4]);
    clean(x->note, sizeof x->note, v[5]);
    clean(x->needs, sizeof x->needs, v[6]);
    x->button = atoi(v[7]) != 0;
    for (int i = 0; i < count; i++) if (!strcmp(c[i]->file, x->file) && !strcmp(c[i]->name, x->name) && same_lines(c[i], x)) { drop(x); return 0; }
    x->id = ++last_id;
    c[count++] = x;
    return x->id;
}

int cheats_add(const char *const v[8], const char *lines, int last, char *err, size_t cap) {
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (!pid) snprintf(err, cap, "choose a game first"); else rc = add(v, lines, err, cap);
    if (last && pid) store();
    pthread_mutex_unlock(&lock);
    return rc;
}

void cheats_open(int id, const char *title_id, const char *name, const char *ver) {
    char f1[256], err[200], *all = NULL;
    struct stat s1;
    pthread_mutex_lock(&lock);
    pid = id;
    nfreed = 0;
    snprintf(title, sizeof title, "%s", title_id);
    snprintf(version, sizeof version, "%s", ver);
    snprintf(key, sizeof key, "%s", *title_id ? title_id : name);
    for (char *k = key; *k; k++) if (!isalnum((unsigned char)*k) && *k != '-') *k = '_';
    file_of(f1, sizeof f1);
    FILE *f = TRAINER ? NULL : fopen(f1, "r");
    if (f && fstat(fileno(f), &s1) == 0 && s1.st_size > 0 && (all = calloc(1, (size_t)s1.st_size + 1))) all[fread(all, 1, (size_t)s1.st_size, f)] = 0;
    for (char *l = all, *next; l && *l; l = next) {
        const char *v[8];
        char *s = l;
        int k = 0;
        next = l + strcspn(l, "\n");
        if (*next) *next++ = 0;
        for (; k < 8 && s; k++) { v[k] = s; if ((s = strchr(s, '\t'))) *s++ = 0; }
        if (k == 8 && s) add(v, s, err, sizeof err);
    }
    free(all);
    if (f) fclose(f);
    if (count) app_log("cheat: %d for %s", count, key);
    pthread_mutex_unlock(&lock);
}

void cheats_close(void) {
    char err[200];
    pthread_mutex_lock(&lock);
    int alive = pid && sys_alive(pid);
    for (int i = count - 1; i >= 0; i--) if (alive && c[i]->on && turn(c[i], 0, err, sizeof err)) app_log("cheat: %s stays: %s", c[i]->name, err);
    for (int i = 0; i < count; i++) drop(c[i]);
    count = pid = 0;
    *key = 0;
    pthread_mutex_unlock(&lock);
}

/* Is the game's code what the files expect? A game can say that it is 01.00 and have the code of 01.04, and then the
 * code is what counts. Three bytes at the very place, or more; a number in the game's data proves nothing. */
int cheats_proven(void) {
    char said[300];
    int yes = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count && !yes; i++) {
        const cheat_t *x = c[i];
        int k = 0;
        uint8_t is[16];
        for (int j = 0; j < x->n; j++) {
            const line_t *l = &x->l[j];
            uint64_t a = where(x, l);
            int n = l->noff < l->n ? l->noff : l->n;
            if (n > (int)sizeof is) n = sizeof is;
            if (n >= 3 && !l->whole && !nothing(l->was_said, n) && is_code(a, n) && sys_read(pid, a, is, (size_t)n) == (size_t)n && !memcmp(is, l->was_said, (size_t)n)) k = 1;
        }
        yes = k && !fits(x, said, sizeof said);
    }
    pthread_mutex_unlock(&lock);
    return yes;
}

int cheats_on(int id, int on, char *err, size_t cap) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    snprintf(err, cap, "it isn't in the list any more");
    for (int i = 0; i < count; i++) if (c[i]->id == id) { rc = turn(c[i], !!on, err, cap); break; }
    pthread_mutex_unlock(&lock);
    return rc;
}

int cheats_del(const char *file, char *err, size_t cap) {
    int rc = 0;
    pthread_mutex_lock(&lock);
    for (int i = count - 1; i >= 0 && !rc; i--) if (!strcmp(c[i]->file, file) && c[i]->on) rc = turn(c[i], 0, err, cap);
    for (int i = count - 1; i >= 0 && !rc; i--) if (!strcmp(c[i]->file, file)) { drop(c[i]); memmove(&c[i], &c[i + 1], (size_t)(--count - i) * sizeof *c); }
    if (!rc) store();
    pthread_mutex_unlock(&lock);
    return rc;
}

/* all: with the lines, to make a trainer of them. */
char *cheats_json(int all, size_t *len) {
    pthread_mutex_lock(&lock);
    size_t size = 100, at = 0;
    for (int i = 0; i < count; i++) { size += 10040 + (size_t)c[i]->n * 80; if (all) for (int k = 0; k < c[i]->n; k++) size += (size_t)(c[i]->l[k].n + c[i]->l[k].noff) * 2; }
    char *out = malloc(size), t[1900], said[300];
    if (out) at = (size_t)sprintf(out, "[");
    for (int i = 0; out && i < count; i++) {
        const cheat_t *x = c[i];
        const char *why = x->on || all ? NULL : fits(x, said, sizeof said);
        const struct { const char *k, *v; } s[] = { { "file", x->file }, { "made", x->made }, { "title", x->title }, { "module", x->module }, { "name", x->name }, { "note", x->note }, { "needs", x->needs }, { "why", why ? why : "" } };
        at += (size_t)sprintf(out + at, "%s{\"id\":%d,\"on\":%s,\"button\":%s,\"right\":%s", i ? "," : "", x->id, x->on ? "true" : "false", x->button ? "true" : "false", right_game(x) ? "true" : "false");
        const cheat_t *first = needed(x); /* what has to go on before it, as long as it is off */
        at += (size_t)sprintf(out + at, ",\"first\":%d", first && !first->on ? first->id : 0);
        for (int k = 0; k < 8; k++) { json_str(t, sizeof t, s[k].v); at += (size_t)sprintf(out + at, ",\"%s\":\"%s\"", s[k].k, t); }
        at += (size_t)sprintf(out + at, ",\"at\":[");
        for (int k = 0; k < x->n && k < 8; k++) { json_str(t, sizeof t, x->module); at += x->l[k].whole ? (size_t)sprintf(out + at, "%s\"%llX\"", k ? "," : "", (unsigned long long)x->l[k].off) : (size_t)sprintf(out + at, "%s\"%s+%llX\"", k ? "," : "", t, (unsigned long long)x->l[k].off); }
        at += (size_t)sprintf(out + at, "],\"places\":%d", x->n);
        if (all) { char *l = lines_text(x); at += (size_t)sprintf(out + at, ",\"lines\":\"%s\"", l ? l : ""); free(l); }
        at += (size_t)sprintf(out + at, "}");
    }
    if (out) at += (size_t)sprintf(out + at, "]");
    pthread_mutex_unlock(&lock);
    *len = at;
    return out;
}

/* ---------- where the page looks for cheats ---------- */

/* GitHub repositories, a line for each. The browser asks them, not the console; here is only the list, so that
 * it is the same on each device. */
static const char USUAL[] = "TeeKay87/HEN-Cheats-Collection\netaHEN/PS5_Cheats\nGoldHEN/GoldHEN_Cheat_Repository\n";
#define LIST 4096
static void list_file(char *out, size_t cap) { snprintf(out, cap, "%s/sources.txt", SYS_DATA_DIR); }

size_t cheats_sources(char out[4096]) {
    char f1[256];
    list_file(f1, sizeof f1);
    FILE *f = fopen(f1, "r");
    size_t n = f ? fread(out, 1, LIST - 1, f) : (size_t)snprintf(out, LIST, "%s", USUAL);
    if (f) fclose(f);
    out[n] = 0;
    return n;
}
/* NULL: the usual ones again. 0, or -1 when a line isn't owner/name or owner/name@branch. */
int cheats_sources_set(const char *t) {
    char f1[256], f2[264];
    int lines = 0;
    list_file(f1, sizeof f1);
    if (!t) { unlink(f1); return 0; }
    if (strlen(t) >= LIST) return -1;
    for (const char *s = t; *s; s += *s == '\n') {
        size_t n = strcspn(s, "\n"), a = strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_."), b;
        if (!n) continue;
        if (!a || s[a] != '/') return -1;
        b = strspn(s + a + 1, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.");
        if (!b) return -1;
        a += 1 + b;
        if (s[a] == '@') a += 1 + strspn(s + a + 1, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.");
        if (a != n || ++lines > 20) return -1;
        s += n;
    }
    snprintf(f2, sizeof f2, "%s.new", f1);
    FILE *f = fopen(f2, "w");
    if (!f) return -1;
    int bad = fputs(t, f) < 0;
    if (fclose(f) != 0 || bad || rename(f2, f1) != 0) { unlink(f2); return -1; }
    return 0;
}

/* ---------- files that other tools have on the console ---------- */

static const char *const DIRS[] = {
    "/data/etaHEN/cheats/json", "/data/etaHEN/cheats/shn", "/data/etaHEN/cheats/mc4", "/data/OnionHEN/cheats",
    "/data/GoldHEN/cheats/json", "/data/GoldHEN/cheats/shn", "/data/GoldHEN/cheats/mc4", "/data/memps/cheats"
};
#define NDIRS (int)(sizeof DIRS / sizeof *DIRS)
static void dir_of(int d, char *out, size_t cap) { if (d == NDIRS - 1) snprintf(out, cap, "%s/cheats", SYS_DATA_DIR); else snprintf(out, cap, "%s", DIRS[d]); }
static int kind(const char *n) { const char *e = strrchr(n, '.'); return e && (!strcasecmp(e, ".json") || !strcasecmp(e, ".shn") || !strcasecmp(e, ".mc4") || !strcasecmp(e, ".xml")); }

char *cheats_files(size_t *len) {
    char want[12], dir[300], full[600], a[1600], b[700];
    pthread_mutex_lock(&lock);
    snprintf(want, sizeof want, "%s", title);
    pthread_mutex_unlock(&lock);
    size_t size = 64 * 1024, at = 1;
    char *out = malloc(size);
    if (!out) return NULL;
    strcpy(out, "[");
    for (int d = 0; *want && d < NDIRS; d++) {
        dir_of(d, dir, sizeof dir);
        DIR *o = opendir(dir);
        for (struct dirent *e; o && (e = readdir(o));) {
            struct stat s;
            if (strncasecmp(e->d_name, want, strlen(want)) || !kind(e->d_name) || at + 2500 > size) continue;
            snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
            if (stat(full, &s) || !S_ISREG(s.st_mode)) continue;
            json_str(a, sizeof a, e->d_name);
            json_str(b, sizeof b, dir);
            at += (size_t)sprintf(out + at, "%s{\"dir\":%d,\"in\":\"%s\",\"name\":\"%s\",\"size\":%lld}", at > 1 ? "," : "", d, b, a, (long long)s.st_size);
        }
        if (o) closedir(o);
    }
    at += (size_t)sprintf(out + at, "]");
    *len = at;
    return out;
}

char *cheats_file(int d, const char *name, size_t *len) {
    char dir[300], full[600];
    struct stat s;
    if (d < 0 || d >= NDIRS || !*name || strchr(name, '/') || !kind(name) || strlen(name) > 255) return NULL;
    dir_of(d, dir, sizeof dir);
    snprintf(full, sizeof full, "%s/%s", dir, name);
    FILE *f = fopen(full, "rb");
    if (!f) return NULL;
    char *b = fstat(fileno(f), &s) == 0 && S_ISREG(s.st_mode) && s.st_size > 0 && s.st_size <= 8 << 20 ? malloc((size_t)s.st_size) : NULL;
    if (b && fread(b, 1, (size_t)s.st_size, f) != (size_t)s.st_size) { free(b); b = NULL; }
    fclose(f);
    *len = b ? (size_t)s.st_size : 0;
    return b;
}

/* ---------- for the menu over the game ---------- */

int cheats_items(menu_item_t *out, int max) {
    int n = 0;
    char said[300];
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count && n < max; i++) {
        const cheat_t *x = c[i], *first = needed(x);
        if (first && first->on) first = NULL;
        const char *why = x->on ? NULL : fits(x, said, sizeof said);
        menu_item_t *m = &out[n++];
        *m = (menu_item_t){ .page = MENU_CHEAT, .id = x->id, .on = x->on, .able = x->on || !why || first, .button = x->button };
        text_cut(m->name, sizeof m->name, x->name);
        if (x->on) { } else if (first) snprintf(m->note, sizeof m->note, "Switches on %.90s, too", first->name);
        else if (why) snprintf(m->note, sizeof m->note, "%.118s", why);
    }
    pthread_mutex_unlock(&lock);
    return n;
}

int cheats_press(int id, char *err, size_t cap) {
    int on = -1, first = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count; i++) if (c[i]->id == id) { const cheat_t *f = needed(c[i]); on = c[i]->on; if (!on && f && !f->on) first = f->id; }
    pthread_mutex_unlock(&lock);
    if (on < 0) { snprintf(err, cap, "it isn't in the list any more"); return -1; }
    if (first && cheats_on(first, 1, err, cap) < 0) return -1;
    return cheats_on(id, !on, err, cap);
}
