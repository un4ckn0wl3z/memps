/* Changes to the game's code, and to its tables of functions (vtables), that can be undone.
 *
 * Whether one is on isn't remembered but read: the bytes are either the old ones or the new ones. If
 * they are neither, the game is another version, and memps keeps its hands off. Nothing is switched on
 * by itself, and all of it is undone when memps lets go of the game: the system may keep the changed
 * code around for the next start. Of a hook only what lies in the gaps stays, where nothing leads to any more.
 *
 * Saved in /data/memps/saved/<title>.patches:
 *   code <module>+<place> <old bytes> <new bytes> <name>
 *   pointer <module>+<place> <module>+<place> <module>+<place> <name>
 *   hook <module>+<place> <old bytes> <new bytes> <pieces> <name>
 * where the pieces are the gaps that the code of one's own lies in, see hook.c:
 *   <place>:<old bytes>:<new bytes>,<place>:... */
#include "app.h"
#include "asm.h"
#include "code.h"
#include "hook.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MANY 128
#define LONG 64

typedef struct { char mod[40]; uint64_t off; } place_t;
typedef struct { uint64_t off; int len; uint8_t was[LONG], now[LONG]; } part_t; /* in the same module as the place itself */
typedef struct { int id, pointer, len, parts; place_t at, from, to; uint8_t was[LONG], now[LONG]; char name[192]; part_t part[PIECES - 1]; } patch_t;
#define PARTS_TEXT ((PIECES - 1) * (LONG * 4 + 24))

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static patch_t p[MANY];
static int     count, last_id, pid;
static char    key[40];

static int place_of(uint64_t a, place_t *o) {
    int n = 0;
    mod_t *m = mod_list(pid, &n);
    const mod_t *in = m ? mod_in(m, n, a) : NULL;
    int ok = in && !in->system;
    if (ok) { snprintf(o->mod, sizeof o->mod, "%s", in->name); o->off = a - in->base; }
    free(m);
    return ok ? 0 : -1;
}
static uint64_t where(const place_t *o) { uint64_t b = mod_base(pid, o->mod); return b ? b + o->off : 0; }
static int place_text(const char *t, place_t *o) {
    uint64_t a;
    path_t w;
    if (addr_parse(t, &a, &w) != 2 || w.n) return -1;
    memcpy(o->mod, w.mod, sizeof o->mod);
    o->off = w.base;
    return 0;
}

/* What has to be there when it is off, and when it is on. */
static int sides(const patch_t *x, uint8_t *off, uint8_t *on) {
    if (!x->pointer) { memcpy(off, x->was, (size_t)x->len); memcpy(on, x->now, (size_t)x->len); return 0; }
    uint64_t a = where(&x->from), b = where(&x->to);
    memcpy(off, &a, 8);
    memcpy(on, &b, 8);
    return a && b ? 0 : -1;
}
enum { OFF, ON, OTHER, AWAY };
static uint64_t part_at(const patch_t *x, int k) { return where(&x->at) - x->at.off + x->part[k].off; }
/* The gaps: ON when all of our code is in them, OFF when each has either that or what was there. After
 * switching it off our code stays there, see turn(). */
static int gaps(const patch_t *x) {
    uint8_t is[LONG];
    int all = 1;
    for (int k = 0; k < x->parts; k++) {
        const part_t *q = &x->part[k];
        if (sys_read(pid, part_at(x, k), is, (size_t)q->len) != (size_t)q->len) return AWAY;
        if (!memcmp(is, q->now, (size_t)q->len)) continue;
        all = 0;
        if (memcmp(is, q->was, (size_t)q->len)) return OTHER;
    }
    return all ? ON : OFF;
}
static int state(const patch_t *x) {
    uint8_t off[LONG], on[LONG], is[LONG];
    uint64_t a = where(&x->at);
    if (!a || sides(x, off, on) || sys_read(pid, a, is, (size_t)x->len) != (size_t)x->len) return AWAY;
    int s = !memcmp(is, on, (size_t)x->len) ? ON : !memcmp(is, off, (size_t)x->len) ? OFF : OTHER, g = x->parts ? gaps(x) : ON;
    return s == OTHER || g == OTHER ? OTHER : g == AWAY ? AWAY : s == ON && g != ON ? OTHER : s;
}

/* Our code into its gaps. */
static int fill(const patch_t *x) {
    for (int k = 0; k < x->parts; k++) {
        uint64_t a = part_at(x, k);
        if (!code_in(pid, a) || !code_in(pid, a + (uint64_t)x->part[k].len - 1) || sys_write_fixed(pid, a, x->part[k].now, (size_t)x->part[k].len) != (size_t)x->part[k].len) return -1;
    }
    return 0;
}

static int turn(patch_t *x, int on, char *err, size_t cap) {
    uint8_t a[LONG], b[LONG];
    int s = state(x);
    if (s == (on ? ON : OFF)) return 0;
    if (s == AWAY) { snprintf(err, cap, "this place isn't there now, or the console guards it"); return -1; }
    if (s == OTHER) { snprintf(err, cap, "something else is at this place. Is it another version of the game?"); return -1; }
    sides(x, a, b);
    if (x->pointer ? !!code_in(pid, where(&x->at)) : !code_in(pid, where(&x->at))) { snprintf(err, cap, "this isn't the right kind of place"); return -1; }
    /* First the code, then the jump to it. When it is switched off only the jump goes: a thread of the game may
     * be in our code just then, and may be made to wait there for long. What stays in the gaps hurts nobody. */
    int bad = x->parts && on && (fill(x) || gaps(x) != ON);
    if (!bad) bad = code_put(pid, where(&x->at), on ? b : a, x->len);
    if (bad || state(x) != (on ? ON : OFF)) { snprintf(err, cap, "the console didn't let it be changed; the Log says why"); return -1; }
    app_log("patch: %s, %s+%llX, %s", on ? "on" : "off", x->at.mod, (unsigned long long)x->at.off, x->name);
    return 0;
}

static void file_of(char *out, size_t cap) { snprintf(out, cap, "%s/saved/%s.patches", SYS_DATA_DIR, key); }
static void hex(char *out, const uint8_t *b, int n) { for (int i = 0; i < n; i++) sprintf(out + i * 2, "%02x", b[i]); out[n * 2] = 0; }
static int unhex(const char *s, uint8_t *b) {
    int n = 0;
    while (*s) {
        if (isspace((unsigned char)*s)) { s++; continue; }
        unsigned v;
        if (n == LONG || !isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1]) || sscanf(s, "%2x", &v) != 1) return -1;
        b[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static void parts_text(const patch_t *x, char out[PARTS_TEXT]) {
    char a[LONG * 2 + 1], b[LONG * 2 + 1];
    size_t at = 0;
    *out = 0;
    for (int k = 0; k < x->parts; k++) { hex(a, x->part[k].was, x->part[k].len); hex(b, x->part[k].now, x->part[k].len); at += (size_t)snprintf(out + at, PARTS_TEXT - at, "%s%llX:%s:%s", k ? "," : "", (unsigned long long)x->part[k].off, a, b); }
}
static int parts_read(const char *t, patch_t *x) {
    for (x->parts = 0; *t; x->parts++) {
        char a[LONG * 2 + 1], b[LONG * 2 + 1];
        unsigned long long off;
        int n = 0;
        part_t *q = &x->part[x->parts];
        if (x->parts == PIECES - 1 || sscanf(t, "%llx:%128[0-9a-fA-F]:%128[0-9a-fA-F]%n", &off, a, b, &n) != 3 || !n) return -1;
        q->off = off;
        q->len = unhex(a, q->was);
        if (q->len < 1 || unhex(b, q->now) != q->len) return -1;
        t += n;
        if (*t && *t++ != ',') return -1;
    }
    /* Only gaps are filled, and the place itself becomes a jump to the first one. */
    for (int k = 0; k < x->parts; k++) for (int i = 0; i < x->part[k].len; i++) if (x->part[k].was[i] != 0xcc && x->part[k].was[i]) return -1;
    int32_t d;
    memcpy(&d, x->now + 1, 4);
    return x->parts && x->len >= 5 && x->now[0] == 0xe9 && x->at.off + 5 + (uint64_t)(int64_t)d == x->part[0].off ? 0 : -1;
}

static void store(void) {
    static char parts[PARTS_TEXT];
    char f1[256], f2[264], a[LONG * 2 + 1], b[LONG * 2 + 1];
    if (!*key || TRAINER) return;
    file_of(f1, sizeof f1);
    if (!count) { unlink(f1); return; }
    snprintf(f2, sizeof f2, "%s.new", f1);
    FILE *f = fopen(f2, "w");
    if (!f) { app_log("patch: %s can't be written", f2); return; }
    for (int i = 0; i < count; i++) {
        const patch_t *x = &p[i];
        if (x->pointer) fprintf(f, "pointer %s+%llX %s+%llX %s+%llX %s\n", x->at.mod, (unsigned long long)x->at.off, x->from.mod, (unsigned long long)x->from.off, x->to.mod, (unsigned long long)x->to.off, x->name);
        else {
            hex(a, x->was, x->len);
            hex(b, x->now, x->len);
            parts_text(x, parts);
            fprintf(f, "%s %s+%llX %s %s %s%s%s\n", x->parts ? "hook" : "code", x->at.mod, (unsigned long long)x->at.off, a, b, parts, x->parts ? " " : "", x->name);
        }
    }
    int bad = ferror(f);
    if (fclose(f) != 0 || bad || rename(f2, f1) != 0) { unlink(f2); app_log("patch: could not be saved"); }
}

static void named(patch_t *x, const char *name) {
    snprintf(x->name, sizeof x->name, "%s", name);
    for (char *c = x->name; *c; c++) if ((unsigned char)*c < ' ') *c = ' ';
}

/* Which change has something between these two places of a module? */
static const patch_t *owner(const char *mod, uint64_t from, uint64_t to) {
    for (int i = 0; i < count; i++) {
        const patch_t *o = &p[i];
        if (strcmp(o->at.mod, mod)) continue;
        if (o->at.off < to && from < o->at.off + (uint64_t)o->len) return o;
        for (int k = 0; k < o->parts; k++) if (o->part[k].off < to && from < o->part[k].off + (uint64_t)o->part[k].len) return o;
    }
    return NULL;
}

/* With the lock held. NULL and *err when it can't be. */
static patch_t *fresh(const patch_t *x, char *err, size_t cap) {
    if (count == MANY) { snprintf(err, cap, "the list is full"); return NULL; }
    uint64_t w = where(&x->at);
    if (w && calls_at(w, w + (uint64_t)x->len)) { snprintf(err, cap, "memps is writing down who calls this place just now. Stop that first"); return NULL; }
    for (int k = -1; k < x->parts; k++) {
        const patch_t *o = k < 0 ? owner(x->at.mod, x->at.off, x->at.off + (uint64_t)x->len) : owner(x->at.mod, x->part[k].off, x->part[k].off + (uint64_t)x->part[k].len);
        if (!o) continue;
        snprintf(err, cap, "there is a change at this place already (%s). Remove that one first", *o->name ? o->name : "without a name");
        return NULL;
    }
    p[count] = *x;
    p[count].id = ++last_id;
    return &p[count++];
}

static int read_line(const char *l, patch_t *x) {
    char kind[8], at[72], a[LONG * 2 + 2], b[LONG * 2 + 2];
    int end = 0;
    memset(x, 0, sizeof *x);
    if (sscanf(l, "%7s %71s %129s %129s%n", kind, at, a, b, &end) != 4 || !end || place_text(at, &x->at)) return -1;
    named(x, l[end] == ' ' ? l + end + 1 : "");
    if (!strcmp(kind, "pointer")) { x->pointer = 1; x->len = 8; return place_text(a, &x->from) || place_text(b, &x->to) ? -1 : 0; }
    x->len = unhex(a, x->was);
    if (!strcmp(kind, "hook")) {
        static char parts[PARTS_TEXT];
        size_t n = strcspn(l + end + (l[end] == ' '), " ");
        const char *q = l + end + (l[end] == ' ');
        if (n >= sizeof parts || x->len < 1 || unhex(b, x->now) != x->len) return -1;
        memcpy(parts, q, n);
        parts[n] = 0;
        named(x, q[n] == ' ' ? q + n + 1 : "");
        return parts_read(parts, x);
    }
    return strcmp(kind, "code") || x->len < 1 || unhex(b, x->now) != x->len ? -1 : 0;
}

void patch_open(int id, const char *title, const char *name) {
    static char l[PARTS_TEXT + 600];
    char f1[256], err[200];
    pthread_mutex_lock(&lock);
    count = 0;
    pid = id;
    snprintf(key, sizeof key, "%s", *title ? title : name);
    for (char *c = key; *c; c++) if (!isalnum((unsigned char)*c) && *c != '-') *c = '_';
    file_of(f1, sizeof f1);
    FILE *f = fopen(f1, "r");
    while (f && fgets(l, sizeof l, f)) {
        patch_t x;
        l[strcspn(l, "\r\n")] = 0;
        if (read_line(l, &x) == 0) fresh(&x, err, sizeof err);
    }
    if (f) fclose(f);
    if (count) app_log("patch: %d for %s", count, key);
    pthread_mutex_unlock(&lock);
}

void patch_close(void) {
    char err[200];
    pthread_mutex_lock(&lock);
    if (pid && sys_alive(pid)) for (int i = count - 1; i >= 0; i--) if (state(&p[i]) == ON && turn(&p[i], 0, err, sizeof err)) app_log("patch: %s stays: %s", p[i].name, err);
    count = pid = 0;
    *key = 0;
    pthread_mutex_unlock(&lock);
}

static int add(const patch_t *x, int on, char *err, size_t cap) {
    patch_t *n = fresh(x, err, cap);
    if (!n) return -1;
    int id = n->id;
    if (on && turn(n, 1, err, cap)) { count--; return -1; }
    store();
    return id;
}

/* nop: the instruction does nothing. never, always: a jump that depends on something. ret: the function
 * ends here at once. bytes: these; what is left of the last instruction becomes nops. */
int patch_code(uint64_t a, const char *how, const char *bytes, const char *name, int on, char *err, size_t cap) {
    patch_t x;
    uint8_t is[LONG + 16] = { 0 }, new[LONG];
    int rc = -1, n = 0, len = 0;
    memset(&x, 0, sizeof x);
    named(&x, name);
    pthread_mutex_lock(&lock);
    size_t got = pid ? sys_read(pid, a, is, sizeof is) : 0;
    if (!pid || !code_in(pid, a) || place_of(a, &x.at)) snprintf(err, cap, "there is no code of the game at this address");
    else if (!got) snprintf(err, cap, "the console guards this code");
    else {
        int one = code_length(is, got), ok = one > 0;
        if (!strcmp(how, "bytes")) { n = unhex(bytes, new); ok = n > 0; if (!ok) snprintf(err, cap, "write bytes in hex, at most %d", LONG); }
        else if (!strcmp(how, "asm")) { ok = one > 0 && (n = asm_at(pid, a, bytes, new, one, err, cap)) > 0; if (one <= 0) snprintf(err, cap, "there is no instruction here"); }
        else if (!strcmp(how, "ret")) { new[0] = 0xc3; n = 1; }
        else if (!strcmp(how, "nop") || !strcmp(how, "never")) { ok &= strcmp(how, "never") || (is[0] & 0xf0) == 0x70 || (is[0] == 0x0f && (is[1] & 0xf0) == 0x80); if (!ok) snprintf(err, cap, "this isn't a jump that depends on something"); }
        else if (!strcmp(how, "always")) {
            if ((is[0] & 0xf0) == 0x70) { new[0] = 0xeb; new[1] = is[1]; n = 2; }
            else if (is[0] == 0x0f && (is[1] & 0xf0) == 0x80) { new[0] = 0x90; new[1] = 0xe9; memcpy(new + 2, is + 2, 4); n = 6; }
            else { ok = 0; snprintf(err, cap, "this isn't a jump that depends on something"); }
        } else { ok = 0; snprintf(err, cap, "no such change"); }
        /* Whole instructions, or what remains of one would be run as something else. */
        while (ok && (len < n || !len)) {
            int l = code_length(is + len, got - (size_t)len);
            if (!l) l = 1;
            len += l;
        }
        if (ok && len > LONG) { ok = 0; snprintf(err, cap, "that is too long"); }
        if (ok) {
            memcpy(x.was, is, (size_t)len);
            memset(x.now, 0x90, (size_t)len);
            memcpy(x.now, new, (size_t)n);
            x.len = len;
            if (!memcmp(x.was, x.now, (size_t)len)) snprintf(err, cap, "that changes nothing"); else rc = add(&x, on, err, cap);
        }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

/* An entry in a table of functions leads elsewhere: to `to`, or to a piece of the game's own code that
 * does nothing, returns 0 or returns 1. No code is written for it. */
int patch_pointer(uint64_t at, uint64_t to, const char *how, const char *name, char *err, size_t cap) {
    static const uint8_t RET[] = { 0xc3 }, ZERO[] = { 0x31, 0xc0, 0xc3 }, ONE[] = { 0xb8, 1, 0, 0, 0, 0xc3 }, ONE_B[] = { 0xb0, 1, 0xc3 };
    patch_t x;
    uint64_t v = 0;
    int rc = -1;
    memset(&x, 0, sizeof x);
    named(&x, name);
    x.pointer = 1;
    x.len = 8;
    pthread_mutex_lock(&lock);
    if (!strcmp(how, "nothing")) to = code_first(pid, RET, sizeof RET);
    else if (!strcmp(how, "zero")) to = code_first(pid, ZERO, sizeof ZERO);
    else if (!strcmp(how, "one") && !(to = code_first(pid, ONE, sizeof ONE))) to = code_first(pid, ONE_B, sizeof ONE_B);
    if (!pid || at % 8 || sys_read(pid, at, &v, 8) != 8 || !code_in(pid, v)) snprintf(err, cap, "there is no pointer to a function at this address");
    else if (place_of(at, &x.at) || code_in(pid, at)) snprintf(err, cap, "only tables in the game's own modules can be changed");
    else if (!code_in(pid, to)) snprintf(err, cap, *how ? "no such piece of code was found in the game" : "that isn't the address of a function in the game");
    else if (place_of(v, &x.from) || place_of(to, &x.to)) snprintf(err, cap, "the function isn't in the game's own modules");
    else if (v == to) snprintf(err, cap, "that changes nothing");
    else rc = add(&x, 1, err, cap);
    pthread_mutex_unlock(&lock);
    return rc;
}

static int taken(uint64_t from, uint64_t to) {
    place_t o;
    return place_of(from, &o) || owner(o.mod, o.off, o.off + (to - from));
}

int patch_taken(uint64_t from, uint64_t to) {
    pthread_mutex_lock(&lock);
    int yes = taken(from, to);
    pthread_mutex_unlock(&lock);
    return yes;
}

/* Code of one's own, see hook.c. With `plan` nothing is changed, and it says what would be. */
int patch_hook(uint64_t a, const char *how, const char *bytes, const char *code, int keep, int raw, const char *name, int on, char *plan, size_t room, char *err, size_t cap) {
    piece_t q[PIECES];
    patch_t *x = calloc(1, sizeof *x);
    uint8_t own[LONG];
    asm_t c[ASM_MAX];
    int rc = -1, typing = !strcmp(how, "asm"), nc = 0, n = *bytes ? unhex(bytes, own) : 0, olds = 0;
    pthread_mutex_lock(&lock);
    if (!x) snprintf(err, cap, "out of memory");
    else if (n < 0) snprintf(err, cap, "write bytes in hex, at most %d", LONG);
    else if (!pid || place_of(a, &x->at)) snprintf(err, cap, "there is no code of the game at this address");
    else if (typing && (nc = asm_text(pid, code, c, err, cap)) < 0) ;
    else if ((n = hook_plan(pid, a, how, own, n, keep, c, nc, raw, taken, q, PIECES, LONG, err, cap)) > 0) {
        for (int k = 0; k < nc; k++) olds += c[k].old;
        named(x, name);
        x->len = q[0].len;
        memcpy(x->was, q[0].was, LONG);
        memcpy(x->now, q[0].now, LONG);
        x->parts = n - 1;
        for (int k = 1; k < n; k++) { x->part[k - 1] = (part_t){ .off = x->at.off + (q[k].a - a), .len = q[k].len }; memcpy(x->part[k - 1].was, q[k].was, LONG); memcpy(x->part[k - 1].now, q[k].now, LONG); }
        if (plan) {
            size_t at = 0;
            char t[900];
            for (int k = 0; k < n && at + 1000 < room; k++) {
                code_text(q[k].a, q[k].now, (size_t)q[k].len, t, sizeof t);
                at += (size_t)snprintf(plan + at, room - at, "%s%s+%llX (%d bytes%s): %s", k ? "\n" : "", x->at.mod, (unsigned long long)(x->at.off + (q[k].a - a)), q[k].len, k ? q[k].was[0] ? ", a gap" : ", behind the last function" : "", t);
            }
            if (typing && !olds) at += (size_t)snprintf(plan + at, room - at, "\n\nThe old instruction doesn't run any more, as there is no \"old\" in your code.");
            /* One instruction that is replaced by one write is safe. Otherwise a thread could be between two that are replaced together. */
            if (q[0].len > code_length(q[0].was, (size_t)q[0].len) || (a & 7) + (uint64_t)q[0].len > 8) snprintf(plan + at, room - at, "\n\nThe jump doesn't get there in one go: should the game run through this place at that very moment, it crashes. That is only likely where code runs all the time.");
            rc = 0;
        } else if ((rc = add(x, on, err, cap)) > 0) app_log("patch: hook, %d gaps, the first at %s+%llX", x->parts, x->at.mod, (unsigned long long)x->part[0].off);
    }
    pthread_mutex_unlock(&lock);
    free(x);
    return rc;
}

int patch_import(int pointer, const char *at, const char *was, const char *now, const char *parts, const char *name, char *err, size_t cap) {
    patch_t x;
    memset(&x, 0, sizeof x);
    named(&x, name);
    x.pointer = pointer;
    int bad = place_text(at, &x.at) != 0;
    if (pointer) { x.len = 8; bad |= place_text(was, &x.from) || place_text(now, &x.to); }
    else { x.len = unhex(was, x.was); bad |= x.len < 1 || unhex(now, x.now) != x.len; if (*parts) bad |= parts_read(parts, &x) != 0; }
    if (bad) { snprintf(err, cap, "this change can't be read"); return -1; }
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (!pid) snprintf(err, cap, "choose a game first");
    else {
        for (int i = 0; i < count; i++) if (p[i].pointer == x.pointer && p[i].len == x.len && !strcmp(p[i].at.mod, x.at.mod) && p[i].at.off == x.at.off && (x.pointer ? !strcmp(p[i].to.mod, x.to.mod) && p[i].to.off == x.to.off : !memcmp(p[i].now, x.now, (size_t)x.len))) rc = 0;
        if (rc < 0) { patch_t *n = fresh(&x, err, cap); if (n) { rc = n->id; store(); } }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int patch_on(int id, int on, char *err, size_t cap) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    snprintf(err, cap, "it isn't in the list any more");
    for (int i = 0; i < count; i++) if (p[i].id == id) rc = turn(&p[i], on, err, cap);
    pthread_mutex_unlock(&lock);
    return rc;
}

int patch_name(int id, const char *name, char *err, size_t cap) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    snprintf(err, cap, "it isn't in the list any more");
    for (int i = 0; i < count; i++) if (p[i].id == id) { named(&p[i], name); store(); rc = 0; }
    pthread_mutex_unlock(&lock);
    return rc;
}

int patch_edit(int id, const char *bytes, char *err, size_t cap) {
    int rc = -1;
    uint8_t new[LONG];
    int n = unhex(bytes, new);
    pthread_mutex_lock(&lock);
    snprintf(err, cap, "it isn't in the list any more");
    for (int i = 0; i < count; i++) {
        patch_t *x = &p[i], y = *x;
        if (x->id != id) continue;
        if (x->parts) { snprintf(err, cap, "this one leads to code of its own; remove it and make it anew"); break; }
        if (x->pointer) { snprintf(err, cap, "this one leads to another function; remove it and choose anew"); break; }
        if (n < 1) { snprintf(err, cap, "write bytes in hex"); break; }
        if (n > x->len) { snprintf(err, cap, "there is only room for %d bytes. For more, remove it and change the instruction anew", x->len); break; }
        memset(y.now, 0x90, (size_t)y.len);
        memcpy(y.now, new, (size_t)n);
        if (!memcmp(y.now, y.was, (size_t)y.len)) { snprintf(err, cap, "that changes nothing"); break; }
        int on = state(x) == ON;
        if (on && turn(x, 0, err, cap)) break;
        patch_t old = *x;
        *x = y;
        if (on && turn(x, 1, err, cap)) { *x = old; break; }
        store();
        rc = 0;
        break;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int patch_del(int id, char *err, size_t cap) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    snprintf(err, cap, "it isn't in the list any more");
    for (int i = 0; i < count; i++) {
        if (p[i].id != id) continue;
        if (state(&p[i]) == ON && turn(&p[i], 0, err, cap)) break; /* never forget what can't be undone */
        memmove(&p[i], &p[i + 1], (size_t)(--count - i) * sizeof *p);
        store();
        rc = 0;
        break;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

char *patch_json(size_t *len) {
    static const char *const words[] = { "off", "on", "other", "away" };
    pthread_mutex_lock(&lock);
    char *out = malloc((size_t)count * (2600 + PARTS_TEXT + 16000) + 100), name[1200], a[330], b[330], ja[660], jb[660];
    size_t at = 0;
    if (out) {
        at = (size_t)sprintf(out, "[");
        for (int i = 0; i < count; i++) {
            const patch_t *x = &p[i];
            json_str(name, sizeof name, x->name);
            at += (size_t)sprintf(out + at, "%s{\"id\":%d,\"kind\":\"%s\",\"name\":\"%s\",\"at\":\"%s+%llX\",\"state\":\"%s\",", i ? "," : "", x->id, x->pointer ? "pointer" : x->parts ? "hook" : "code", name, x->at.mod, (unsigned long long)x->at.off, words[state(x)]);
            if (x->pointer) at += (size_t)sprintf(out + at, "\"was\":\"%s+%llX\",\"now\":\"%s+%llX\"}", x->from.mod, (unsigned long long)x->from.off, x->to.mod, (unsigned long long)x->to.off);
            else {
                uint64_t w = where(&x->at);
                code_text(w, x->was, (size_t)x->len, a, sizeof a);
                code_text(w, x->now, (size_t)x->len, b, sizeof b);
                json_str(ja, sizeof ja, a);
                json_str(jb, sizeof jb, b);
                at += (size_t)sprintf(out + at, "\"wast\":\"%s\",\"nowt\":\"%s\",\"was\":\"", ja, jb);
                hex(out + at, x->was, x->len);
                at += (size_t)x->len * 2;
                at += (size_t)sprintf(out + at, "\",\"now\":\"");
                hex(out + at, x->now, x->len);
                at += (size_t)x->len * 2;
                if (x->parts) {
                    static char t[900], jt[1800];
                    at += (size_t)sprintf(out + at, "\",\"parts\":\"");
                    parts_text(x, out + at);
                    at += strlen(out + at);
                    at += (size_t)sprintf(out + at, "\",\"own\":[");
                    for (int k = 0; k < x->parts; k++) {
                        code_text(part_at(x, k), x->part[k].now, (size_t)x->part[k].len, t, 700);
                        json_str(jt, 860, t);
                        at += (size_t)sprintf(out + at, "%s[\"%s+%llX\",\"%s\"]", k ? "," : "", x->at.mod, (unsigned long long)x->part[k].off, jt);
                    }
                    at += (size_t)sprintf(out + at, "]}");
                } else at += (size_t)sprintf(out + at, "\"}");
            }
        }
        at += (size_t)sprintf(out + at, "]");
    }
    pthread_mutex_unlock(&lock);
    *len = at;
    return out;
}

/* An object with virtual functions begins with a pointer to a table of them. */
char *functions_json(uint64_t a, size_t *len, const char **err) {
    uint64_t v = 0, table = 0, f[200];
    int id, n = 0, object = 0;
    pthread_mutex_lock(&lock);
    id = pid;
    pthread_mutex_unlock(&lock);
    a &= ~7ull;
    *err = "no table of functions was found here. Give the address of an object that has one, or of the table itself";
    if (!id || mem_system_page(a, a + 8) || sys_read(id, a, &v, 8) != 8) return NULL;
    if (code_in(id, v)) table = a;
    else if (v % 8 == 0 && v >> 47 == 0 && v && !mem_system_page(v, v + 8)) { uint64_t w = 0; if (sys_read(id, v, &w, 8) == 8 && code_in(id, w)) { table = v; object = 1; } }
    if (!table) return NULL;
    size_t got = sys_read(id, table, f, sizeof f) / 8, rn = 0, at = 0;
    while (n < (int)got && code_in(id, f[n])) n++;
    char *rows = code_rows(id, f, n, &rn), *out = rows ? malloc(rn + (size_t)n * 120 + 300) : NULL, s[72];
    mod_text(id, table, s, sizeof s);
    if (out) {
        at = (size_t)sprintf(out, "{\"object\":%s,\"table\":\"%llx\",\"s\":\"%s\",\"code\":%s,\"at\":[", object ? "true" : "false", (unsigned long long)table, s, rows);
        for (int i = 0; i < n; i++) at += (size_t)sprintf(out + at, "%s\"%llx\"", i ? "," : "", (unsigned long long)table + (unsigned long long)i * 8);
        at += (size_t)sprintf(out + at, "]}");
    } else *err = "out of memory";
    free(rows);
    *len = at;
    return out;
}

int patch_items(menu_item_t *out, int max) {
    int n = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count && n < max; i++) {
        menu_item_t *m = &out[n++];
        int s = state(&p[i]);
        *m = (menu_item_t){ .page = MENU_CHANGE, .id = p[i].id, .on = s == ON, .able = s == ON || s == OFF };
        text_cut(m->name, sizeof m->name, *p[i].name ? p[i].name : "No name");
        snprintf(m->note, sizeof m->note, "%s", s == OTHER ? "Something else is at this place" : s == AWAY ? "This place isn't there now" : "");
    }
    pthread_mutex_unlock(&lock);
    return n;
}
