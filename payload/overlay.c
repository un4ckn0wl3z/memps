/* Code of our own that lives in the game: the ground for a menu drawn over it. Without a debugger, without a file
 * the game would have to load, and without a HEN. On Windows this is called manual mapping.
 *
 *  1. A game asks for its controller all the time, through a pointer in its data that the system filled in when
 *     it started. That pointer is led to a few bytes behind the game's last function (gate.S).
 *  2. Through them memps can have the game's own thread do an errand, as the system only gives memory to who
 *     asks for it himself: call this function, with these arguments, and tell what it said. So the game asks
 *     for some memory.
 *  3. memps puts the module (inside/) into it as a loader would: its pieces to their places, the addresses in
 *     it set right, the system's functions looked up in the game's own libraries. Then the memory may be run.
 *  4. The game's thread calls the module once, which starts a thread of its own and from then on sees the
 *     controller before the game does.
 *
 * What tells memps and the game's code of each other is the box, next to the game's variables. When it ends, the
 * pointers are put back, the thread ends, and the memory stays with the game for the next time. */
#include "app.h"
#include "code.h"
#include "hook.h"
#include "inside/inside.h"
#include "trainer.h"

#include <elf.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* FreeBSD and Linux don't call them the same. */
enum { PLAIN = 1, GLOB_DAT = 6, JUMP_SLOT = 7, RELATIVE = 8 };
#define SLOTS 4
#define ROOMS 12
#define SHARED 0x1000 /* bytes at the start of our memory for inside_t, before the module */
#define WORK   0x800  /* and at the end for code that is run now and then, with what it is given behind it */
static const char MARK[16] = "memps:inside:6";

typedef struct {
    char     mark[16];
    uint32_t state, count;           /* gate.S: 0 nothing, 1 an errand, 2 on it, 3 done; how often it came by */
    uint64_t next;                   /* where the game goes on */
    uint64_t fn, arg[6], result;
    uint64_t gate, real, slot[SLOTS];
    uint64_t flip[WAYS], flip_real[WAYS], flip_slot[WAYS][SLOTS]; /* where the game says that a picture is finished: straight into the module */
    uint64_t mem, size;              /* what the game was given */
    struct { uint64_t at, len; } room[ROOMS]; /* and for the menu, where the graphics chip can read */
    uint64_t scrap[2], end;
} box_t;
_Static_assert(offsetof(box_t, next) == 0x18 && offsetof(box_t, arg) == 0x28 && offsetof(box_t, result) == 0x58, "gate.S counts on it");

enum { OFF, STARTING, ON, STOPPING };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, one = PTHREAD_MUTEX_INITIALIZER; /* one: starting and ending */
static pthread_t  worker;
static int        started, pid;
static atomic_int stop, is, beats, pads, buttons, frames, shown, box_on, drawn, left_out; /* beats, pads and frames: in a second */
static uint64_t   screen[SCREENS];
static int        screens, wide, high;
static uint32_t   a_row;   /* bytes in a row of a screen that is nothing but rows, as in some PS4 games. 0: tiles */
static int        bgra;    /* and there blue comes first */
enum { PS5_TILES, NEO_TILES, PS4_TILES }; /* as the PS4 Pro has them, and the plain PS4 */
static int        order;   /* how the points lie in their tile */
static int        by_chip; /* a PS4 game that leaves it all to the graphics chip, so our commands have to go there, too */
enum { M_OFF, M_READY, M_OPEN, M_FAILED };
static atomic_int menu_want, menu_is;
static char       title[100];
static char       said[300], through[40];
static uint64_t   box_at, memory, work_at;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    va_list v;
    va_start(v, fmt);
    pthread_mutex_lock(&lock);
    vsnprintf(said, sizeof said, fmt, v);
    app_log("overlay: %s", said);
    pthread_mutex_unlock(&lock);
    va_end(v);
}
static int64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
/* A page that the game has not written to yet may not be writable yet either. */
static int put(uint64_t a, const void *b, size_t n) { return sys_write(pid, a, b, n) == n || sys_write_fixed(pid, a, b, n) == n ? 0 : -1; }
static int get(uint64_t a, void *b, size_t n) { return sys_read(pid, a, b, n) == n ? 0 : -1; }
static int put4(uint64_t a, uint32_t v) { return put(a, &v, 4); }
#define BOX(field)    (box_at + offsetof(box_t, field))
#define INSIDE(field) (memory + offsetof(inside_t, field))

/* ---------- where the game asks for its controller ---------- */

static int find_slots(uint64_t fn, uint64_t *out) {
    enum { STEP = 1 << 20 };
    int n = 0, nm = 0, na = 0;
    mod_t *mods = mod_list(pid, &nm);
    map_t *m = sys_maps(pid, &na);
    uint8_t *b = malloc(STEP), *ok = malloc(STEP / SYS_PAGE + 1);
    for (int i = 0; mods && m && b && ok && i < nm; i++) {
        if (mods[i].system) continue;
        for (int k = 0; k < na; k++) {
            uint64_t lo = m[k].start > mods[i].base ? m[k].start : mods[i].base, hi = m[k].end < mods[i].base + mods[i].size ? m[k].end : mods[i].base + mods[i].size;
            if (m[k].prot & MAP_X) continue;
            for (uint64_t a = lo & ~(uint64_t)(SYS_PAGE - 1); lo < hi && a < hi && n < SLOTS && !atomic_load(&stop); a += STEP) {
                size_t len = hi - a < STEP ? (size_t)(hi - a) : STEP;
                mem_read(pid, a, b, len, ok);
                for (size_t q = 0; q + 8 <= len && n < SLOTS; q += 8) {
                    uint64_t v;
                    memcpy(&v, b + q, 8);
                    if (v == fn && a + q >= lo && (a + q < box_at || a + q >= box_at + sizeof(box_t))) out[n++] = a + q; /* not our own note of it */
                }
            }
        }
    }
    free(ok);
    free(b);
    free(m);
    free(mods);
    return n;
}

/* ---------- the game's screens ---------- */

/* A game draws into one of two or three screens while another is shown. It has told the system where they are in a
 * list: for each an address, and three numbers that are 0 when the picture isn't compressed. That list is still there.
 * A screen is made of tiles of 128 x 128 points and 64 KB, in rows, and the next one mostly follows right behind. */
static const struct { int w, h; } SIZES[] = { { 3840, 2160 }, { 3200, 1800 }, { 2880, 1620 }, { 2560, 1440 }, { 1920, 1080 }, { 1280, 720 } };
static uint64_t bytes_of(int w, int h) { return (uint64_t)((w + 127) / 128) * (uint64_t)((h + 127) / 128) << 16; }
static int like_screen(const uint64_t e[4]) { return e[0] >> 32 && !(e[0] >> 47) && !(e[0] & 0xffff) && !e[1] && !e[2] && !e[3]; }

static void find_screens(void) {
    enum { STEP = 1 << 20, MORE = SCREENS * 32 };
    int nm = 0, na = 0, found = 0;
    mod_t *mods = mod_list(pid, &nm);
    map_t *m = sys_maps(pid, &na);
    uint8_t *b = malloc(STEP + MORE), *ok = malloc((STEP + MORE) / SYS_PAGE + 2), c;
    screens = wide = high = 0;
    for (int i = 0; mods && m && b && ok && i < nm; i++) {
        if (strcmp(mods[i].name, "eboot.bin")) continue;
        for (int k = 0; k < na; k++) {
            uint64_t lo = m[k].start > mods[i].base ? m[k].start : mods[i].base, hi = m[k].end < mods[i].base + mods[i].size ? m[k].end : mods[i].base + mods[i].size;
            if (!(m[k].prot & MAP_W) || m[k].prot & MAP_X) continue;
            for (uint64_t a = lo; a < hi && !atomic_load(&stop); a += STEP) {
                size_t len = hi - a < STEP + MORE ? (size_t)(hi - a) : STEP + MORE;
                mem_read(pid, a, b, len, ok);
                for (size_t q = 0; q + 64 <= len && q < STEP; q += 8) {
                    uint64_t e[4], at[SCREENS];
                    int n = 0, size = -1;
                    while (n < SCREENS && q + (size_t)n * 32 + 32 <= len) { memcpy(e, b + q + n * 32, 32); if (!like_screen(e)) break; at[n++] = e[0]; }
                    if (n < 2) continue;
                    uint64_t d = at[1] > at[0] ? at[1] - at[0] : at[0] - at[1];
                    for (size_t z = 0; z < sizeof SIZES / sizeof *SIZES && size < 0; z++) { uint64_t y = bytes_of(SIZES[z].w, SIZES[z].h); if (d == y || d == ((y + 0x1fffff) & ~0x1fffffull)) size = (int)z; }
                    for (int z = 0; z < n && size >= 0; z++) if (get(at[z], &c, 1) || get(at[z] + bytes_of(SIZES[size].w, SIZES[size].h) - 1, &c, 1)) size = -1;
                    if (size < 0) continue;
                    if (!found++) { memcpy(screen, at, sizeof at); screens = n; wide = SIZES[size].w; high = SIZES[size].h; }
                    app_log("overlay: %d screens of %d x %d at %llx, from a list at %llx", n, SIZES[size].w, SIZES[size].h, (unsigned long long)at[0], (unsigned long long)(a + q));
                }
            }
        }
    }
    if (!found) app_log("overlay: no list of screens was found, so nothing can be shown or drawn");
    free(ok);
    free(b);
    free(m);
    free(mods);
}

/* A PS4 game keeps what the graphics chip has to know of a picture it draws into as the chip's own registers: where it
 * is, how wide and high, and in what order. There are two or three alike for its screens. */
typedef struct { uint32_t at, pitch, slice, view, info, attrib; } target_t;
static int like_target(const target_t *t, int *w, int *h) {
    uint32_t x = ((t->pitch & 0x7ff) + 1) * 8, n = (t->slice & 0x3fffff) + 1;
    if (t->at < 0x10000 || t->pitch & ~0x7ff007ffu || t->slice >> 22 || t->view || t->info & 0x70000083) return 0; /* the address is in units of 256 bytes */
    for (size_t z = 0; z < sizeof SIZES / sizeof *SIZES; z++) if (x >= (uint32_t)SIZES[z].w && x < (uint32_t)SIZES[z].w + 128 && !(n * 64 % x)) {
        uint32_t y = n * 64 / x;
        if (y >= (uint32_t)SIZES[z].h && y < (uint32_t)SIZES[z].h + 128) { *w = SIZES[z].w; *h = SIZES[z].h; return (int)x; }
    }
    return 0;
}
/* May the processor write to all of it? The menu is put there by the game's own thread. */
static int all_ours(const map_t *m, int n, uint64_t a, uint64_t end) {
    for (int i = 0; i < n && a < end; i++) if (m[i].start <= a && m[i].end > a) { if ((m[i].prot & (MAP_R | MAP_W)) != (MAP_R | MAP_W)) return 0; a = m[i].end; }
    return a >= end;
}
/* Screens in rows, and screens in tiles. Which of them the game uses is only known once its pictures come by. */
typedef struct { uint64_t at[SCREENS]; int n, w, h, bgra, order, rows, may; uint32_t row; } look_t;
static look_t plain, tiled;
static int like_look(const target_t *t, look_t *l) {
    memset(l, 0, sizeof *l);
    const uint32_t how = t->attrib & 31, kind = t->info >> 2 & 31, swap = t->info >> 11 & 3, x = (uint32_t)like_target(t, &l->w, &l->h);
    if (!x || kind != 10 || swap > 1 || (how != 8 && (how != 10 || x != (uint32_t)(l->w + 127) / 128 * 128))) return 0;
    l->row = x * 4;
    l->bgra = (int)swap;
    l->rows = how == 8;
    l->order = t->info >> 31 ? NEO_TILES : PS4_TILES; /* the chip's "alternate" tiles */
    return 1;
}
/* Does it begin with a whole tile? */
static int on_tile(uint64_t at, const look_t *l) { return l->rows || !(at & (l->order == NEO_TILES ? 0xffff : 0x7fff)); }
static void find_targets(void) {
    enum { STEP = 1 << 20, FAR = 0x100, MORE = SCREENS * FAR };
    int nm = 0, na = 0, told = 0;
    mod_t *mods = mod_list(pid, &nm);
    map_t *m = sys_maps(pid, &na);
    uint8_t *b = malloc(STEP + MORE), *ok = malloc((STEP + MORE) / SYS_PAGE + 2);
    memset(&plain, 0, sizeof plain);
    memset(&tiled, 0, sizeof tiled);
    for (int i = 0; mods && m && b && ok && i < nm; i++) {
        if (strcmp(mods[i].name, "eboot.bin")) continue;
        for (int k = 0; k < na; k++) {
            uint64_t lo = m[k].start > mods[i].base ? m[k].start : mods[i].base, hi = m[k].end < mods[i].base + mods[i].size ? m[k].end : mods[i].base + mods[i].size;
            if (!(m[k].prot & MAP_W) || m[k].prot & MAP_X) continue;
            for (uint64_t a = lo; a < hi && !atomic_load(&stop); a += STEP) {
                size_t len = hi - a < STEP + MORE ? (size_t)(hi - a) : STEP + MORE;
                mem_read(pid, a, b, len, ok);
                for (size_t q = 0; q + sizeof(target_t) <= len && q < STEP; q += 4) {
                    target_t t, u;
                    uint64_t at[SCREENS];
                    int w, h, n = 1, points;
                    size_t apart = 0;
                    memcpy(&t, b + q, sizeof t);
                    if (!(points = like_target(&t, &w, &h))) continue;
                    const uint64_t row = (uint64_t)points * 4, whole = ((uint64_t)(t.slice & 0x3fffff) + 1) * 256;
                    at[0] = (uint64_t)t.at << 8;
                    for (size_t d = sizeof t; d <= FAR && !apart; d += 4) {
                        if (q + d + sizeof u > len) break;
                        memcpy(&u, b + q + d, sizeof u);
                        if (!memcmp(&u.pitch, &t.pitch, sizeof t - 4) && (u.at > t.at ? u.at - t.at : t.at - u.at) >= whole >> 8) apart = d;
                    }
                    if (!apart) continue;
                    for (; n < SCREENS && q + apart * (size_t)n + sizeof u <= len; n++) { memcpy(&u, b + q + apart * (size_t)n, sizeof u); if (u.at == t.at || memcmp(&u.pitch, &t.pitch, sizeof t - 4)) break; at[n] = (uint64_t)u.at << 8; }
                    look_t l;
                    int known = like_look(&t, &l), may = 1;
                    for (int z = 0; z < n; z++) { may &= all_ours(m, na, at[z], at[z] + row * (uint64_t)h); if (known && !on_tile(at[z], &l)) known = 0; }
                    if (told++ < 8) app_log("overlay: %d pictures of %d x %d at %llx, as the chip is told of them at %llx: order %u%s, kind %u.%u%s", n, w, h, (unsigned long long)at[0], (unsigned long long)(a + q), t.attrib & 31, t.info >> 31 ? " (Pro)" : "", t.info >> 2 & 31, t.info >> 11 & 3, may ? "" : ", not to be written to");
                    look_t *to = l.rows ? &plain : &tiled;
                    if (known && !to->n && (may || !l.rows)) { *to = l; to->n = n; to->may = may; memcpy(to->at, at, sizeof at); }
                    q += apart * (size_t)n - 4;
                }
            }
        }
    }
    free(ok);
    free(b);
    free(m);
    free(mods);
}
static void lists_memory(box_t *x, inside_t *s);
static uint32_t in_order(uint32_t v) { return bgra ? (v & 0xff00ff00u) | (v >> 16 & 0xff) | (v & 0xff) << 16 : v; }

/* Where a point lies in its tile: each bit of the place is made of these bits of x and y ("64KB_R_X", as the chip
 * has it for four bytes a point). The lowest two are within the point. */
static uint32_t in_tile(uint32_t x, uint32_t y) {
    static const uint8_t X[] = { 0, 0, 1, 2, 0, 0, 0, 4, 8, 16, 64, 32, 0, 16, 0, 64 }, Y[] = { 0, 0, 0, 0, 1, 2, 4, 0, 8, 16, 32, 64, 8, 0, 64, 0 };
    uint32_t at = 0;
    for (int i = 2; i < 16; i++) at |= (uint32_t)(!!(x & X[i]) ^ !!(y & Y[i])) << i;
    return at;
}

/* The same for a PS4's screen, with x and y from its corner: the tile of 8 x 8 points, then the channel of the memory, then
 * the bank, which changes from one tile to the next. A Pro has twice the channels, half the banks, and tiles of
 * 128 x 128 points and 64 KB; the plain one's are only 64 points high, and 32 KB.
 * The Pro's channels aren't those of AMD's tables: they were worked out from a picture of a game on a PS5, by which order
 * makes the edges of all small tiles fit. */
static uint32_t lies(uint32_t x, uint32_t y) {
    if (order == PS5_TILES) return in_tile(x, y);
#define X(i) (x >> (i) & 1)
#define Y(i) (y >> (i) & 1)
    uint32_t at = X(0) << 2 | X(1) << 3 | Y(0) << 4 | X(2) << 5 | Y(1) << 6 | Y(2) << 7;
    if (order == NEO_TILES) return at | (X(3) ^ X(4) ^ Y(3)) << 8 | (X(4) ^ Y(4)) << 9 | (X(5) ^ Y(5)) << 10 | (X(6) ^ Y(5)) << 11 | (X(7) ^ Y(6)) << 12 | (X(8) ^ Y(5) ^ Y(6)) << 13 | (X(9) ^ Y(4)) << 14 | Y(3) << 15;
    return at | (X(3) ^ X(4) ^ Y(3)) << 8 | (X(4) ^ Y(4)) << 9 | (X(5) ^ Y(5)) << 10 | (X(6) ^ Y(6)) << 11 | (X(7) ^ Y(5) ^ Y(6)) << 12 | (X(8) ^ Y(4)) << 13 | (X(9) ^ Y(3)) << 14;
#undef X
#undef Y
}
static uint32_t tile_high(void) { return order == PS4_TILES ? 64 : 128; } /* they are all 128 wide */
static uint32_t tile_bytes(void) { return tile_high() * 512; }

/* What the game has shown last, every fourth point each way, as a BMP. Only reads. deep: 10 bits a colour (HDR). */
char *overlay_picture(int deep, size_t *len) {
    pthread_mutex_lock(&lock);
    int w = wide, h = high, i = atomic_load(&shown), p = pid, yes = atomic_load(&is) == ON && screens > 0;
    uint64_t at = yes ? screen[i < screens ? i : 0] : 0;
    uint32_t each = a_row;
    int blue = bgra, high_ = (int)tile_high();
    const size_t bytes = tile_bytes();
    pthread_mutex_unlock(&lock);
    if (!yes) return NULL;
    int ow = w / 4, oh = h / 4, row = (ow * 3 + 3) & ~3, across = (w + 127) / 128;
    size_t size = 54 + (size_t)row * (size_t)oh;
    uint8_t *out = calloc(1, size), *tile = malloc(0x10000);
    if (!out || !tile) { free(out); free(tile); return NULL; }
    const uint32_t head[] = { (uint32_t)size, 0, 54, 40, (uint32_t)ow, (uint32_t)-oh, 1 | 24 << 16, 0, (uint32_t)(row * oh), 2835, 2835 };
    memcpy(out, "BM", 2);
    memcpy(out + 2, head, sizeof head);
    if (each) for (int y = 0; y < h; y += 4) {
        if (sys_read(p, at + (uint64_t)y * each, tile, (size_t)w * 4) != (size_t)w * 4) continue;
        for (int x = 0; x < w; x += 4) { uint8_t *o = out + 54 + y / 4 * row + x / 4 * 3, *v = tile + x * 4; o[1] = v[1]; o[2] = v[blue ? 2 : 0]; o[0] = v[blue ? 0 : 2]; }
    }
    else for (int ty = 0; ty * high_ < h; ty++) for (int tx = 0; tx < across; tx++) {
        if (sys_read(p, at + (uint64_t)(ty * across + tx) * bytes, tile, bytes) != bytes) continue;
        for (int y = ty * high_; y < (ty + 1) * high_ && y < h; y += 4) for (int x = tx * 128; x < (tx + 1) * 128 && x < w; x += 4) {
            uint32_t v;
            memcpy(&v, tile + lies((uint32_t)x, (uint32_t)y), 4);
            v = in_order(v);
            uint8_t *o = out + 54 + y / 4 * row + x / 4 * 3;
            if (deep) { o[2] = (uint8_t)(v >> 2); o[1] = (uint8_t)(v >> 12); o[0] = (uint8_t)(v >> 22); } else { o[2] = (uint8_t)v; o[1] = (uint8_t)(v >> 8); o[0] = (uint8_t)(v >> 16); }
        }
    }
    free(tile);
    *len = size;
    return (char *)out;
}

/* A box in every picture from now on, or no longer. */
int overlay_box(int on, char *err, size_t cap) {
    int rc = -1;
    pthread_mutex_lock(&lock);
    if (atomic_load(&is) != ON) snprintf(err, cap, "put it in first");
    else if (on && !screens) snprintf(err, cap, "the game's screens weren't found, see the Log");
    else if (on && !atomic_load(&frames)) snprintf(err, cap, "the game's pictures don't come by here; it may show them in another way");
    else if (put4(INSIDE(box), on ? 1 : 0)) snprintf(err, cap, "the game's memory can't be written to");
    else { rc = 0; atomic_store(&box_on, on); app_log("overlay: box %s", on ? "on" : "off"); }
    pthread_mutex_unlock(&lock);
    return rc;
}

/* ---------- errands ---------- */

/* 0 when the game's thread has done it. It doesn't come by while the game is stopped or in the background. */
static int call(const char *what, uint64_t fn, const uint64_t arg[6], int secs, uint64_t *result) {
    uint32_t s = 0;
    if (put(BOX(arg), arg, 48) || put(BOX(fn), &fn, 8) || put4(BOX(state), 1)) { say("the game's memory can't be written to (%s)", what); return -1; }
    for (int64_t until = now_ms() + secs * 1000; now_ms() < until && sys_alive(pid);) {
        if (get(BOX(state), &s, 4)) break;
        if (s == 3) { get(BOX(result), result, 8); put4(BOX(state), 0); return 0; }
        if (s == 1 && atomic_load(&stop)) break;
        usleep(2000);
    }
    if (s == 1) { /* taken back, unless the thread has come by after all */
        put4(BOX(state), 0);
        usleep(50 * 1000);
    }
    say(s == 2 ? "the game didn't come back from %s. Close it and start it anew" : "the game didn't come by to do it (%s). Is it running in the foreground?", what);
    return -1;
}

/* One errand of the user's at a time. The thread below does it, as all errands go over the one box. */
static pthread_mutex_t jobs = PTHREAD_MUTEX_INITIALIZER;
static struct { uint8_t code[PLACE_CODE], b[PLACE_MAX]; int n, n2, rc; uint64_t from; char err[200]; } job;
static atomic_int job_is; /* 1: to be done, 2: on it, 3: done */
static int work(const uint8_t *code, int n, const void *b, int n2, uint64_t from, char *err, size_t cap) {
    uint64_t v = 0;
    _Static_assert(PLACE_CODE + PLACE_MAX <= WORK, "no room");
    if (put(work_at, code, (size_t)n) || put(work_at + PLACE_CODE, b, (size_t)n2)) { snprintf(err, cap, "the game's memory can't be written to"); return -1; }
    for (int i = 0; i < 40 && !atomic_load(&stop); i++) {
        if (call("going there", work_at, (const uint64_t[6]){ work_at + PLACE_CODE, from }, 5, &v)) { overlay_said(err, cap); return -1; }
        if ((uint32_t)v == 1) return 0;
        usleep(25 * 1000);
    }
    snprintf(err, cap, "the game can't do it just now. Try again while you are playing");
    return -1;
}
int overlay_run(const uint8_t *code, int n, const void *b, int n2, uint64_t from, char *err, size_t cap) {
    if (atomic_load(&is) != ON) { snprintf(err, cap, "this game needs memps in it for that: In the game, then Put it in"); return -1; }
    if (n < 1 || n > PLACE_CODE || n2 > PLACE_MAX) { snprintf(err, cap, "that is too long"); return -1; }
    if (pthread_equal(pthread_self(), worker)) return work(code, n, b, n2, from, err, cap); /* out of the menu */
    pthread_mutex_lock(&jobs);
    memcpy(job.code, code, (size_t)n);
    memcpy(job.b, b, (size_t)n2);
    job.n = n;
    job.n2 = n2;
    job.from = from;
    atomic_store(&job_is, 1);
    int rc = -1, one_ = 1;
    for (int i = 0; i < 3000 && atomic_load(&job_is) != 3 && (atomic_load(&is) == ON || atomic_load(&job_is) == 2); i++) usleep(5000);
    if (atomic_load(&job_is) == 3) { rc = job.rc; snprintf(err, cap, "%s", job.err); }
    else { atomic_compare_exchange_strong(&job_is, &one_, 0); snprintf(err, cap, "memps was taken out of the game meanwhile"); }
    atomic_store(&job_is, 0);
    pthread_mutex_unlock(&jobs);
    return rc;
}

/* ---------- the module ---------- */

/* Makes the module ready to run at `to`. NULL, or what is wrong. Everything in the file is our own. */
static const char *map_module(uint64_t to, uint8_t **image, size_t *size, uint64_t *entry, char *name, size_t cap) {
    const uint8_t *f = (const uint8_t *)inside_elf;
    size_t len = (size_t)(inside_elf_end - inside_elf);
    const Elf64_Ehdr *e = (const void *)f;
    *image = NULL;
    *size = 0;
    if (len < sizeof *e || memcmp(e->e_ident, ELFMAG, 4)) return "this memps carries no module";
    const Elf64_Phdr *p = (const void *)(f + e->e_phoff);
    const Elf64_Dyn *d = NULL;
    for (int i = 0; i < e->e_phnum; i++) if (p[i].p_type == PT_LOAD && p[i].p_vaddr + p[i].p_memsz > *size) *size = p[i].p_vaddr + p[i].p_memsz;
    uint8_t *b = *image = calloc(1, *size + 16);
    if (!b) return "no memory";
    for (int i = 0; i < e->e_phnum; i++) {
        if (p[i].p_type == PT_LOAD) memcpy(b + p[i].p_vaddr, f + p[i].p_offset, p[i].p_filesz);
        if (p[i].p_type == PT_DYNAMIC) d = (const void *)(f + p[i].p_offset);
    }
    uint64_t v[32] = { 0 };
    for (; d && d->d_tag; d++) if (d->d_tag < 32) v[d->d_tag] = d->d_un.d_val;
    const Elf64_Sym *sym = (const void *)(b + v[DT_SYMTAB]);
    const struct { uint64_t at, n; } lists[] = { { v[DT_RELA], v[DT_RELASZ] }, { v[DT_JMPREL], v[DT_PLTRELSZ] } };
    for (int l = 0; l < 2; l++) for (uint64_t i = 0; i < lists[l].n / sizeof(Elf64_Rela); i++) {
        Elf64_Rela r;
        memcpy(&r, b + lists[l].at + i * sizeof r, sizeof r);
        uint64_t value = 0, type = ELF64_R_TYPE(r.r_info);
        if (type == RELATIVE) value = to + (uint64_t)r.r_addend;
        else if (type == GLOB_DAT || type == JUMP_SLOT || type == PLAIN) {
            const Elf64_Sym *s = &sym[ELF64_R_SYM(r.r_info)];
            snprintf(name, cap, "%s", (const char *)b + v[DT_STRTAB] + s->st_name);
            value = s->st_shndx ? to + s->st_value : sys_symbol(pid, name);
            if (!value && ELF64_ST_BIND(s->st_info) != STB_WEAK) return "a function of the system isn't there in this game";
            if (type == PLAIN) value += (uint64_t)r.r_addend;
        } else return "the module needs something that isn't known here";
        if (r.r_offset + 8 > *size) return "the module is damaged";
        memcpy(b + r.r_offset, &value, 8);
    }
    *entry = to + e->e_entry;
    return NULL;
}

static void put_gate(uint8_t *b, size_t n) {
    static const uint64_t hole = 0x1122334455667788ull;
    memcpy(b, gate_code, n);
    for (size_t i = 0; i + 8 <= n; i++) if (!memcmp(b + i, &hole, 8)) memcpy(b + i, &box_at, 8);
}

/* ---------- from beginning to end ---------- */

/* Everything back, as far as it got. 1: a thread of the game may still be in our code. */
static int undo(box_t *x) {
    uint32_t s = INSIDE_NEW;
    int stuck = 0;
    if (!box_at || !x->real || !sys_alive(pid)) return 0;
    if (memory) { put4(INSIDE(menu), 0); put4(INSIDE(box), 0); }
    for (int k = 0; k < WAYS; k++) for (int i = 0; i < SLOTS; i++) {
        uint64_t v = 0, at = x->flip_slot[k][i];
        if (at && !get(at, &v, 8) && v == x->flip[k] && sys_write_fixed(pid, at, &x->flip_real[k], 8) != 8) say("the pointer at %llx couldn't be put back", (unsigned long long)at);
    }
    put(BOX(next), &x->real, 8);
    for (int i = 0; i < SLOTS; i++) {
        uint64_t v = 0;
        if (x->slot[i] && !get(x->slot[i], &v, 8) && v == x->gate && sys_write_fixed(pid, x->slot[i], &x->real, 8) != 8) say("the pointer at %llx couldn't be put back", (unsigned long long)x->slot[i]);
    }
    if (memory && !get(INSIDE(state), &s, 4) && s == INSIDE_RUNS) {
        put4(INSIDE(stop), 1);
        for (int i = 0; i < 100 && sys_alive(pid) && !get(INSIDE(state), &s, 4) && s == INSIDE_RUNS; i++) usleep(20 * 1000);
        stuck = s == INSIDE_RUNS;
    }
    usleep(100 * 1000);
    return stuck;
}

/* What a PS4 game draws into last before it shows screen 0, 1, ..., out of its own commands. */
static void learnt(void) {
    inside_t s;
    look_t l, first;
    target_t t;
    int n = 0, na = 0;
    if (get(memory, &s, sizeof s)) return;
    for (; n < SCREENS && s.seen[n].times; n++) {
        memcpy(&t, s.seen[n].reg, sizeof t);
        if (!n) app_log("overlay: screen 0 is drawn into at %llx: %08x %08x %08x %08x", (unsigned long long)t.at << 8, t.pitch, t.slice, t.info, t.attrib);
        if (!like_look(&t, &l) || !on_tile((uint64_t)t.at << 8, &l)) { app_log("overlay: that isn't an order that is known here"); return; }
        if (!n) first = l;
        else if (l.w != first.w || l.row != first.row || l.rows != first.rows || l.bgra != first.bgra || l.order != first.order) return;
        first.at[n] = (uint64_t)t.at << 8;
    }
    if (n < 2) return;
    first.n = n;
    first.may = 1;
    map_t *m = sys_maps(pid, &na);
    for (int i = 0; i < n; i++) first.may &= m && all_ours(m, na, first.at[i], first.at[i] + (uint64_t)first.row * (uint64_t)first.h);
    free(m);
    app_log("overlay: so the game itself says that its screens are at %llx, %llx%s", (unsigned long long)first.at[0], (unsigned long long)first.at[1], tiled.n && !first.rows && !memcmp(tiled.at, first.at, 16) ? ", as was found" : "");
    *(first.rows ? &plain : &tiled) = first;
}

/* Screen 0, 1, ... of a game that sends its commands at one place and shows the picture at another. First its commands say
 * which pictures could be screens. Then either they also say on which screen the chip waited before, or it shows by which
 * of them stay as they are after each was shown. */
static int order_fits(const int *who, int n, const look_t *all) {
    int up = 1, down = 1;
    for (int i = 1; i < n; i++) { up &= all->at[who[i]] > all->at[who[i - 1]]; down &= all->at[who[i]] < all->at[who[i - 1]]; }
    return up || down; /* as games ask for them one after the other */
}
static void watched(box_t *x, const char *const *ways) {
    inside_t s;
    look_t all = { 0 }, l;
    uint64_t label[FOUND] = { 0 };
    int any = 0, na = 0, n[2] = { 0 };
    for (int k = 0; k < 2; k++) {
        uint64_t f[4];
        int w = BY_SEND + k, nf = sys_symbols(pid, ways[w], f, 4);
        for (int i = 0; i < nf && !n[k]; i++) { x->flip_real[w] = f[i]; n[k] = find_slots(f[i], x->flip_slot[w]); }
        any += n[k];
    }
    if (!any) { app_log("overlay: nor is it known how the game sends its commands"); return; }
    say("looking which pictures the game draws into");
    if (put(INSIDE(flip_real), x->flip_real, sizeof x->flip_real) || put(BOX(flip), x->flip, (2 + SLOTS) * WAYS * 8) || put4(INSIDE(watch), 1)) return;
    for (int k = 0; k < 2; k++) for (int i = 0; i < n[k]; i++) if (sys_write_fixed(pid, x->flip_slot[BY_SEND + k][i], &x->flip[BY_SEND + k], 8) != 8) app_log("overlay: a pointer couldn't be led to the module");
    for (int i = 0; i < 40 && !atomic_load(&stop); i++) usleep(25 * 1000);
    put4(INSIDE(watch), 0);
    if (get(memory, &s, sizeof s)) return;

    map_t *m = sys_maps(pid, &na);
    for (int i = 0; i < FOUND && s.found[i].times; i++) { /* the largest ones of a kind, if there are several */
        target_t t;
        memcpy(&t, s.found[i].reg, sizeof t);
        const uint64_t at = (uint64_t)t.at << 8;
        const int fits = like_look(&t, &l) && on_tile(at, &l), may = fits && m && all_ours(m, na, at, at + (uint64_t)l.row * (uint64_t)l.h);
        app_log("overlay: drawn into %u times: %llx, %08x %08x %08x %08x%s", s.found[i].times, (unsigned long long)at, t.pitch, t.slice, t.info, t.attrib, !fits ? ", not in an order that is known here" : !may ? ", not to be written to" : "");
        if (!may) continue;
        if (all.n && (l.w != all.w || l.row != all.row || l.rows != all.rows || l.bgra != all.bgra || l.order != all.order)) { if (l.w <= all.w) continue; all.n = 0; }
        if (all.n == SCREENS) continue;
        int k = all.n;
        memcpy(l.at, all.at, sizeof l.at);
        l.at[k] = at;
        label[k] = s.found[i].label;
        l.n = k + 1;
        l.may = 1;
        all = l;
    }
    free(m);
    if (all.n < 2) { app_log("overlay: too few of them to be the game's screens"); return; }

    int who[SCREENS] = { 0 }, got = 0;
    uint64_t lo = ~0ull;
    for (int i = 0; i < all.n; i++) if (label[i] < lo) lo = label[i];
    for (int i = 0; i < all.n; i++) { uint64_t d = (label[i] - lo) / 8; if (lo && label[i] % 8 == 0 && d < (uint64_t)all.n && !(got >> d & 1)) { got |= 1 << d; who[d] = i; } }
    if (got == (1 << all.n) - 1) { got = all.n; app_log("overlay: the chip waits for each of them, which says which is which"); }
    else {
        got = 0;
        memcpy(s.probe, all.at, sizeof all.at);
        const uint64_t span = (uint64_t)all.row * (uint64_t)((all.h + 63) / 64 * 64);
        if (put(INSIDE(probe), s.probe, sizeof all.at) || put(INSIDE(probe_bytes), &span, 8) || put4(INSIDE(probes), (uint32_t)all.n)) return;
        say("looking which of its screens is which: let something move in the game");
        for (int w = 0; w < 120 && !got && !atomic_load(&stop); w++) {
            usleep(100 * 1000);
            if (get(memory, &s, sizeof s)) break;
            int ns = 0, ways_ = 0, enough = 1, perm[SCREENS], still[SCREENS] = { 0 };
            while (ns < SCREENS && s.shown[ns]) ns++;
            if (ns < 2 || ns > all.n) continue;
            for (int i = 0; i < ns; i++) enough &= s.shown[i] >= 12;
            for (int c = 0; c < all.n; c++) { uint32_t sum = 0; for (int i = 0; i < ns; i++) sum += s.changed[i][c]; still[c] = !sum; } /* nothing is drawn there at all */
            if (!enough) continue;
            int tries = 1;
            for (int i = 0; i < ns; i++) tries *= all.n;
            for (int q = 0; q < tries; q++) { /* there are few */
                int v = q, ok = 1;
                for (int i = 0; i < ns; i++, v /= all.n) {
                    perm[i] = v % all.n;
                    ok &= !still[perm[i]] && s.changed[i][perm[i]] * 12 <= s.shown[i];
                    for (int j = 0; j < i; j++) ok &= perm[j] != perm[i];
                }
                if (ok && order_fits(perm, ns, &all)) { ways_++; memcpy(who, perm, sizeof who); }
            }
            if (ways_ == 1) got = ns;
        }
        put4(INSIDE(probes), 0);
        for (int i = 0; i < SCREENS && s.shown[i]; i++) app_log("overlay: screen %d was shown %u times, and then they had changed %u, %u, %u, %u times", i, s.shown[i], s.changed[i][0], s.changed[i][1], s.changed[i][2], s.changed[i][3]);
        if (!got) { app_log("overlay: that doesn't say which is which. Go where something moves, take memps' code out of the game, and put it in again"); return; }
    }
    l = all;
    l.n = got;
    for (int i = 0; i < got; i++) l.at[i] = all.at[who[i]];
    *(l.rows ? &plain : &tiled) = l;
}

/* The way of each finished picture goes through the module, too. Without it the rest still works. */
static void begin_picture(box_t *x, const inside_t *now) {
    static const char *const ways[WAYS] = { "sceAgcDcbSetFlip", "sceVideoOutSubmitFlip", "sceGnmSubmitAndFlipCommandBuffers", "sceGnmSubmitAndFlipCommandBuffersForWorkload", "sceGnmSubmitCommandBuffers", "sceGnmSubmitCommandBuffersForWorkload" };
    inside_t s = { .name = "memps", .list = { now->list[0], now->list[1] } };
    int n[WAYS] = { 0 }, all = 0;
    uint32_t came[WAYS] = { 0 };
    say("looking for the game's screens");
    a_row = 0;
    bgra = by_chip = 0;
    order = PS5_TILES;
    screens = wide = high = 0;
    memset(x->flip_slot, 0, sizeof x->flip_slot);
    memcpy(x->flip, now->flip, sizeof x->flip);
    s.nop = sys_symbol(pid, "sceAgcCbNop");
    s.event = sys_symbol(pid, "sceAgcDcbEventWrite");
    s.acquire = sys_symbol(pid, "sceAgcDcbAcquireMem");
    for (int k = 0; k < BY_SEND && !n[BY_DCB]; k++) { /* a PS5 game has its one way; a PS4 game may well know two and use one */
        uint64_t f[4];
        int nf = sys_symbols(pid, ways[k], f, 4);
        if (k == BY_DCB && (!s.nop || !s.event || !s.acquire)) continue;
        for (int i = 0; i < nf && !n[k]; i++) { x->flip_real[k] = f[i]; n[k] = find_slots(f[i], x->flip_slot[k]); }
        if (n[k]) app_log("overlay: pictures by %s, %d pointers, the first at %llx", ways[k], n[k], (unsigned long long)x->flip_slot[k][0]);
        all += n[k];
    }
    if (!all) { app_log("overlay: the game doesn't show its pictures in a way that is known here"); return; }
    if (n[BY_DCB]) find_screens(); else find_targets();
    const size_t from = offsetof(inside_t, screen);
    if (put(INSIDE(flip_real), x->flip_real, sizeof x->flip_real) || put(memory + from, (uint8_t *)&s + from, sizeof s - from)) { app_log("overlay: the module couldn't be told of the pictures"); return; }
    if (put4(INSIDE(learn), n[BY_GNM] || n[BY_GNM_LOAD] ? 8 : 0) || put(BOX(flip), x->flip, (2 + SLOTS) * WAYS * 8)) return; /* so that a later memps can put it back */
    for (int k = 0; k < WAYS; k++) for (int i = 0; i < n[k]; i++) if (sys_write_fixed(pid, x->flip_slot[k][i], &x->flip[k], 8) != 8) app_log("overlay: a pointer couldn't be led to the module");

    if (!n[BY_DCB]) {
        uint32_t most = 0;
        for (int i = 0; i < 150 && most < 12 && !atomic_load(&stop) && !get(INSIDE(came), came, sizeof came); i++) { usleep(20 * 1000); most = came[BY_SUBMIT] + came[BY_GNM] + came[BY_GNM_LOAD]; }
        put4(INSIDE(learn), 0);
        app_log("overlay: %u pictures came by sceVideoOutSubmitFlip, %u by sceGnmSubmitAndFlip...", came[BY_SUBMIT], came[BY_GNM] + came[BY_GNM_LOAD]);
        by_chip = most ? came[BY_GNM] + came[BY_GNM_LOAD] > came[BY_SUBMIT] : !n[BY_SUBMIT];
        learnt();
        if (!by_chip && most && !(plain.n && plain.may)) watched(x, ways); /* and if it finds nothing, what was found before has to do */
        const look_t *l = tiled.n && (by_chip || tiled.may) ? &tiled : &plain;
        if (!by_chip && plain.n) l = &plain;
        if (!l->n || (by_chip && l->rows)) { app_log("overlay: %s, so nothing can be shown or drawn", l->n ? "its screens are plain rows, which isn't known here for a game like this" : "no screens were found in an order that is known here"); return; }
        memcpy(screen, l->at, sizeof screen);
        screens = l->n;
        wide = l->w;
        high = l->h;
        bgra = l->bgra;
        if (l->rows) a_row = l->row; else order = l->order;
        app_log("overlay: %d screens of %d x %d at %llx, %s", screens, wide, high, (unsigned long long)screen[0], l->rows ? "plain rows" : order == NEO_TILES ? "the Pro's tiles" : "the PS4's tiles");
    }
    if (!screens) return;
    const int row = (wide + 127) / 128, k = (int)(128 / tile_high());
    if (a_row) { s.row = a_row; s.left = s.top = 128; }
    memcpy(s.screen, screen, sizeof s.screen);
    s.screen_bytes = bytes_of(wide, high);
    s.hand = !a_row && !by_chip && !n[BY_DCB];
    s.colour = in_order(0xff20a0ff); /* orange; the lowest byte is red */
    for (; s.stripes < 2u * (uint32_t)k; s.stripes++) { s.stripe[s.stripes].at = (((uint32_t)k + s.stripes) * (uint32_t)row + 1) * tile_bytes(); s.stripe[s.stripes].bytes = 4 * tile_bytes(); } /* 512 x 256 points */
    if (by_chip) { lists_memory(x, &s); s.screens = 0; }
    if (put(memory + from, (uint8_t *)&s + from, sizeof s - from) || put4(INSIDE(screens), (uint32_t)screens)) { screens = 0; app_log("overlay: the module couldn't be told of the screens"); }
}

static int begin(box_t *x) {
    static const char *const asks[] = { "scePadReadState", "scePadRead", "scePadReadStateExt", "scePadReadExt" };
    char err[200], name[80] = "";
    uint64_t slot[SLOTS] = { 0 }, real = 0, game, v, entry;
    int n = 0;
    say("looking for where the game asks for the controller");
    game = mod_base(pid, "eboot.bin");
    if (!game) { say("the game isn't there yet"); return -1; }

    if (!code_readable(pid)) { say("the console guards this game's code, so nothing can be put there"); return -1; }

    /* Has memps been here before, in this very run of the game? */
    if (!(box_at = calls_box(pid, game, sizeof *x, MARK, err, sizeof err))) { say("%s", err); return -1; }
    if (get(box_at, x, sizeof *x)) { say("the game's memory can't be read"); return -1; }
    if (!memcmp(x->mark, MARK, 16)) {
        for (size_t i = 0; i < sizeof asks / sizeof *asks && !real; i++) if (sys_symbol(pid, asks[i]) == x->real) real = x->real;
        if (!real) { box_at = 0; say("what an earlier memps left in the game can't be read. Close the game and start it anew"); return -1; }
        memory = x->mem;
        uint32_t s = 0, kept[2] = { 0 };
        if (memory && !get(INSIDE(state), &s, 4) && s == INSIDE_RUNS) { /* does somebody look after it? */
            get(INSIDE(kept), &kept[0], 4);
            usleep(700 * 1000);
            get(INSIDE(kept), &kept[1], 4);
            if (kept[0] != kept[1]) { box_at = memory = 0; say("memps or a trainer is in this game already. Take it out there first"); return -1; }
        }
        if (undo(x)) { x->mem = 0; say("what an earlier memps left in the game doesn't end; taking new memory"); }
    } else memset(x, 0, sizeof *x);
    memory = 0;

    for (size_t i = 0; i < sizeof asks / sizeof *asks && !n && !atomic_load(&stop); i++) {
        if (!(real = sys_symbol(pid, asks[i]))) continue;
        n = find_slots(real, slot);
        snprintf(name, sizeof name, "%s", asks[i]);
    }
    if (atomic_load(&stop)) return -1;
    if (!n) { say("the game has no pointer to the system's controller functions yet. Play for a moment, then try again"); return -1; }
    pthread_mutex_lock(&lock);
    snprintf(through, sizeof through, "%s", name);
    pthread_mutex_unlock(&lock);

    const size_t len = (size_t)(gate_code_end - gate_code);
    uint8_t code[400], there[400];
    if (len > sizeof code) { say("the gate is too long"); return -1; }
    put_gate(code, len);
    if (!x->gate || get(x->gate, there, len) || memcmp(code, there, len)) {
        if (!(x->gate = hook_room(pid, (int)len, patch_taken))) { say("there is no room behind the game's last function"); return -1; }
        if (sys_write_fixed(pid, x->gate, code, len) != len || get(x->gate, there, len) || memcmp(code, there, len)) { say("the code behind the game's last function couldn't be written"); return -1; }
    }
    memcpy(x->mark, MARK, 16);
    memcpy(x->slot, slot, sizeof slot);
    memset(x->flip_slot, 0, sizeof x->flip_slot);
    x->state = x->count = 0;
    x->next = x->real = real;
    x->end = 1;
    if (put(box_at, x, sizeof *x)) { say("the box couldn't be written"); return -1; }
    app_log("overlay: %s at %llx, %d pointers, the first at %llx; gate %llx, box %llx", name, (unsigned long long)real, n, (unsigned long long)slot[0], (unsigned long long)x->gate, (unsigned long long)box_at);
    for (int i = 0; i < n; i++) if (sys_write_fixed(pid, slot[i], &x->gate, 8) != 8) { say("the pointer to %s couldn't be led to memps", name); return -1; }

    say("waiting for the game to ask for the controller");
    uint32_t count = 0;
    for (int i = 0; i < 1000 && count < 2 && !atomic_load(&stop) && sys_alive(pid); i++) { usleep(20 * 1000); if (get(BOX(count), &count, 4)) break; }
    if (atomic_load(&stop)) return -1;
    if (count < 2) { say("the game didn't ask for the controller within 20 seconds. Bring it to the foreground, then try again"); return -1; }

    uint8_t *image;
    size_t size, whole;
    const char *bad = map_module(0, &image, &size, &entry, name, sizeof name); /* how big it is, and whether all is there */
    free(image);
    if (bad) { say("%s (%s)", bad, name); return -1; }
    const size_t lists = (SHARED + size + 15) & ~(size_t)15;
    whole = (lists + 2 * ERRANDS * sizeof(errand_t) + WORK + 0xffff) & ~(size_t)0xffff;
    if (!x->mem || x->size < whole) {
        uint64_t ask = sys_symbol(pid, "mmap");
        say("asking for %zu KB of memory in the game's name", whole >> 10);
        if (!ask) { say("the game's mmap wasn't found"); return -1; }
        if (call("asking for memory", ask, (const uint64_t[6]){ 0, whole, 3, 2 | (uint64_t)SYS_MAP_ANON, (uint64_t)-1, 0 }, 10, &v)) return -1;
        if (v < 0x10000 || v >> 47 || v % SYS_PAGE) { say("the system gave the game no memory (%llx)", (unsigned long long)v); return -1; }
        memory = v;
        if (call("filling it", x->gate + (uint64_t)(gate_fill - gate_code), (const uint64_t[6]){ memory, whole }, 10, &v)) return -1;
        int rc = sys_runnable(pid, memory, whole);
        if (rc > 0) { uint64_t p = sys_symbol(pid, "mprotect"); rc = p && !call("making it run", p, (const uint64_t[6]){ memory, whole, 7 }, 10, &v) && !v ? 0 : -1; }
        if (rc) { memory = 0; say("the system doesn't let the new memory run"); return -1; }
        x->mem = memory;
        x->size = whole;
        put(BOX(mem), &x->mem, 16);
    }
    memory = x->mem;
    work_at = memory + lists + 2 * ERRANDS * sizeof(errand_t);

    inside_t shared = { .magic = INSIDE_MAGIC, .pad_real = real, .name = "memps", .list = { memory + lists, memory + lists + ERRANDS * sizeof(errand_t) } };
    bad = map_module(memory + SHARED, &image, &size, &entry, name, sizeof name);
    if (!bad && (put(memory, &shared, sizeof shared) || put(memory + SHARED, image, size))) bad = "the module couldn't be written into the game";
    uint8_t *check = malloc(size + 1);
    if (!bad && (!check || get(memory + SHARED, check, size) || memcmp(check, image, size))) bad = "the module isn't in the game as it was written";
    free(check);
    free(image);
    if (bad) { say("%s", bad); return -1; }
    if (call("starting the module", entry, (const uint64_t[6]){ memory }, 10, &v)) return -1;
    if ((int)v) { say("the module couldn't start its thread (%d)", (int)v); return -1; }
    for (int i = 0; i < 100 && !get(memory, &shared, sizeof shared) && !shared.beats; i++) usleep(20 * 1000);
    if (!shared.beats || !shared.pad) { say("the module's thread doesn't run"); return -1; }
    if (put(BOX(next), &shared.pad, 8)) { say("the controller couldn't be led through the module"); return -1; }
    begin_picture(x, &shared);
    return 0;
}

/* ---------- the menu ---------- */

#define OPENS 0x100400u /* L1 and the touchpad */
static uint32_t    *drawing;  /* as menu.cpp makes it, row by row */
static uint8_t     *tiles;    /* as it is in the game */
static int          across, down;
static uint32_t     fresh;
static uint64_t     rows_at[2];
static uint64_t     shared_list[2];
static menu_item_t *item;
static int          items;
#define ITEMS 1200

/* Memory of the game's that the graphics chip can read as well. A game has taken nearly all of it for itself, so what
 * is left is taken in pieces, and some is left for the game. */
#define KB 1024ull
#define WANTED (2304 * KB)
#define LEAST  (384 * KB + more)
static uint64_t more; /* for our commands, in a PS4 game */
static struct { uint64_t at, len; } rooms[ROOMS]; /* what of it is for the menu's pieces */
static uint32_t most; /* how many commands there is room for */
#define A_ROW  (96 * KB) /* what a row of tiles full of names takes, in the smallest pieces */
#define LEFT   (128 * KB)
static uint64_t room_of(const box_t *x) { uint64_t n = 0; for (int i = 0; i < ROOMS; i++) n += x->room[i].len; return n; }
static int room_add(box_t *x, uint64_t at, uint64_t len, const char *how) {
    uint64_t v;
    int i = 0;
    while (i < ROOMS && x->room[i].len) i++;
    if (i == ROOMS || at < 0x10000 || at >> 47 || at % SYS_PAGE) return -1;
    if (call("filling it", x->gate + (uint64_t)(gate_fill - gate_code), (const uint64_t[6]){ at, len }, 10, &v)) return -1;
    x->room[i].at = at;
    x->room[i].len = len;
    app_log("overlay: %llu KB for the menu at %llx, %s", (unsigned long long)(len >> 10), (unsigned long long)at, how);
    return put(BOX(room), x->room, sizeof x->room);
}
/* Calls f, which leaves two numbers in the box. Its answer, or -1 when the game didn't come by. */
static int ask2(const char *what, uint64_t f, const uint64_t arg[6], uint64_t out[2]) {
    uint64_t v = 0, no[2] = { 0, 0 };
    if (put(BOX(scrap), no, 16) || call(what, f, arg, 10, &v) || get(BOX(scrap), out, 16)) return -1;
    return (int)v;
}
static int menu_memory(box_t *x) {
    const char *const why = "asking for the menu's memory";
    const uint64_t both = 0x33, here = BOX(scrap); /* to read and write, for the processor and for the graphics chip */
    uint64_t out[2], v, end = sys_symbol(pid, "sceKernelGetDirectMemorySize"), avail = sys_symbol(pid, "sceKernelAvailableDirectMemorySize"), take = sys_symbol(pid, "sceKernelAllocateDirectMemory"), map = sys_symbol(pid, "sceKernelMapDirectMemory"), back = sys_symbol(pid, "sceKernelReleaseDirectMemory");
    int rc, taken = 0;
    struct { uint64_t at, len; } had[ROOMS];
    if (room_of(x) >= LEAST) return 0;
    if (!end || !take || !map) { /* only where there is no such thing, for the tests: in two pieces */
        uint64_t f = sys_symbol(pid, "mmap");
        for (int i = 0; f && i < 2; i++) if (call(why, f, (const uint64_t[6]){ 0, 512 * KB, 3, 2 | (uint64_t)SYS_MAP_ANON, (uint64_t)-1, 0 }, 10, &v) || room_add(x, v, 512 * KB, "plain")) return -1;
        return f ? 0 : -1;
    }
    if (call("asking how much there is", end, (const uint64_t[6]){ 0 }, 10, &end)) return -1;
    uint64_t big = WANTED + more;
    for (int i = 0; i < 40 && taken < ROOMS && room_of(x) < WANTED + more && big >= 16 * KB; i++) {
        uint64_t n = WANTED + more - room_of(x);
        if (n > big) n = big;
        if (avail) {
            rc = ask2("asking what is free", avail, (const uint64_t[6]){ 0, end, SYS_PAGE, here, here + 8 }, out);
            if (rc == -1) return -1;
            app_log("overlay: the largest free piece: %llu KB, answer %x", rc ? 0 : (unsigned long long)(out[1] >> 10), (unsigned)rc);
            if (!rc) { /* of the first one some stays there; small ones only if it can't be helped */
                uint64_t can = out[1] - (taken || out[1] < 2 * LEFT ? 0 : LEFT);
                if (can < 32 * KB || (can <= LEFT && room_of(x) >= LEAST)) break;
                if (n > can) n = can;
            }
        }
        n &= ~(uint64_t)(SYS_PAGE - 1);
        if (!n) break;
        int kind = 12;
        if ((rc = ask2(why, take, (const uint64_t[6]){ 0, end, n, SYS_PAGE, (uint64_t)kind, here }, out)) > 0 || rc < -1) rc = ask2(why, take, (const uint64_t[6]){ 0, end, n, SYS_PAGE, (uint64_t)(kind = 0), here }, out);
        if (rc == -1) return -1;
        if (rc) { app_log("overlay: %llu KB: answer %x", (unsigned long long)(n >> 10), (unsigned)rc); big = n / 2; continue; }
        uint64_t phys = out[0];
        rc = ask2("asking to see it", map, (const uint64_t[6]){ here + 8, n, both, 0, phys, SYS_PAGE }, out);
        if (rc == -1) return -1;
        if (rc || room_add(x, out[1], n, kind ? "kind 12" : "kind 0")) { app_log("overlay: it can't be seen: answer %x", (unsigned)rc); if (back) call("giving it back", back, (const uint64_t[6]){ phys, n }, 10, &v); break; }
        had[taken].at = phys;
        had[taken++].len = n;
    }
    if (room_of(x) >= LEAST) return 0;

    /* The other sort, which the game's ordinary memory comes from. Whether the graphics chip may read it is asked for
     * in a few ways. */
    uint64_t flex = sys_symbol(pid, "sceKernelAvailableFlexibleMemorySize"), named = sys_symbol(pid, "sceKernelMapNamedFlexibleMemory"), plain = sys_symbol(pid, "mmap"), may = sys_symbol(pid, "sceKernelMprotect"), un = sys_symbol(pid, "munmap");
    if (flex && (rc = ask2("asking what else is free", flex, (const uint64_t[6]){ here }, out)) != -1) app_log("overlay: of the other sort %llu KB are free, answer %x", (unsigned long long)(out[0] >> 10), (unsigned)rc);
    for (uint64_t n = 1536 * KB + more; n >= LEAST && room_of(x) < LEAST; n /= 2) {
        static const uint64_t rights[] = { 0x33, 0x13 };
        for (int k = 0; k < (more ? 1 : 2) && named; k++) { /* for our commands it has to write, too */
            rc = ask2(why, named, (const uint64_t[6]){ here, n, rights[k], 0, INSIDE(name) }, out);
            if (rc == -1) return -1;
            app_log("overlay: %llu KB of it with rights %llx: answer %x", (unsigned long long)(n >> 10), (unsigned long long)rights[k], (unsigned)rc);
            if (!rc) return room_add(x, out[0], n, "flexible");
        }
        if (!plain || !may) continue;
        if (call(why, plain, (const uint64_t[6]){ 0, n, 3, 2 | (uint64_t)SYS_MAP_ANON, (uint64_t)-1, 0 }, 10, &v)) return -1;
        if (v < 0x10000 || v >> 47) continue;
        uint64_t at = v;
        for (int k = 0; k < (more ? 1 : 2); k++) {
            if (call("asking for the rights", may, (const uint64_t[6]){ at, n, rights[k] }, 10, &v)) return -1;
            app_log("overlay: %llu KB, rights %llx afterwards: answer %x", (unsigned long long)(n >> 10), (unsigned long long)rights[k], (unsigned)v);
            if (!(int)v) return room_add(x, at, n, "plain, with rights");
        }
        if (un) call("giving it back", un, (const uint64_t[6]){ at, n }, 10, &v);
    }
    if (room_of(x) >= LEAST) return 0;
    say("the game has only %llu KB left that the menu could use, and it needs %llu", (unsigned long long)(room_of(x) >> 10), LEAST >> 10);
    memset(x->room, 0, sizeof x->room);
    put(BOX(room), x->room, sizeof x->room);
    for (int i = 0; i < taken && back; i++) if (call("giving it back", back, (const uint64_t[6]){ had[i].at, had[i].len }, 10, &v)) return -1;
    return -1;
}

/* A PS4 game's chip takes our commands out of memory, for each screen a list of its own. They lie at the end of what there
 * is, and the menu's pieces have the rest. */
static void lists_memory(box_t *x, inside_t *s) {
    for (most = ERRANDS; most >= 1500; most /= 2) {
        const uint32_t each = (most * 28 + 1024 + 0xfff) & ~0xfffu;
        more = (uint64_t)each * (uint64_t)screens;
        if (menu_memory(x)) { if (most / 2 < 1500 || atomic_load(&stop)) break; continue; }
        memcpy(rooms, x->room, sizeof rooms);
        int k = 0;
        for (; k < screens; k++) {
            int best = 0;
            for (int i = 1; i < ROOMS; i++) if (rooms[i].len > rooms[best].len) best = i;
            if (rooms[best].len < each) break;
            rooms[best].len -= each;
            s->cmd[k] = rooms[best].at + rooms[best].len;
            put4(s->cmd[k] + each - 64, 0);
        }
        if (k < screens || s->cmd[0] >> 40) continue;
        s->cmd_bytes = each;
        app_log("overlay: room for %u commands for each screen, the first at %llx", most, (unsigned long long)s->cmd[0]);
        return;
    }
    memset(s->cmd, 0, sizeof s->cmd);
    memset(rooms, 0, sizeof rooms);
    app_log("overlay: no room for our commands, so nothing can be drawn");
}

/* Where the processor puts the menu in, any memory will do. Both pictures of it in one piece. */
static int rows_memory(box_t *x, uint64_t len) {
    uint64_t v, f = sys_symbol(pid, "mmap");
    if (x->room[0].len >= len) return 0;
    if (!f) { say("the game's mmap wasn't found"); return -1; }
    if (call("asking for the menu's memory", f, (const uint64_t[6]){ 0, len, 3, 2 | (uint64_t)SYS_MAP_ANON, (uint64_t)-1, 0 }, 10, &v)) return -1;
    if (v < 0x10000 || v >> 47 || v % SYS_PAGE) { say("the game has no %llu KB left for the menu (%llx)", (unsigned long long)(len >> 10), (unsigned long long)v); return -1; }
    memset(x->room, 0, sizeof x->room);
    return room_add(x, v, len, "plain");
}
/* Brings over what is new since this one of the two was written last. */
static int rows_send(void) {
    static part_of_t part[1024];
    const size_t w = (size_t)across * 128, h = (size_t)down * 128;
    const uint32_t next = fresh + 1;
    const int k = next & 1;
    uint32_t *now = (uint32_t *)(void *)tiles, *had = now + w * h * (size_t)(1 + k), *last = now + w * h * (size_t)(2 - k), done = 0;
    int np = 0;
    for (size_t i = 0; i < w * h; i++) now[i] = in_order(drawing[i]);
    if (fresh && !memcmp(now, last, w * h * 4)) return 0;
    for (size_t y = 0; y < h; y++) {
        if (fresh > 1 && !memcmp(now + y * w, had + y * w, w * 4)) continue;
        if (np && part[np - 1].to + part[np - 1].len == rows_at[k] + y * w * 4) part[np - 1].len += (uint32_t)(w * 4);
        else if (np < 1024) part[np++] = (part_of_t){ rows_at[k] + y * w * 4, now + y * w, (uint32_t)(w * 4) };
        else return -1;
    }
    for (int i = 0; i < 50 && !get(INSIDE(flushed), &done, 4) && done != fresh; i++) usleep(2000);
    if (sys_write_parts(pid, part, np) || put4(INSIDE(fresh), next)) return -1;
    memcpy(had, now, w * h * 4);
    fresh = next;
    return 0;
}

/* The pieces of the picture that aren't plain, each of `grain` bytes: 8 x 8 points or a few of those. */
typedef struct { uint64_t hash; uint32_t last; } grain_t; /* last: the newest list that has it */
static grain_t  *grains;
static uint8_t  *kept_in;  /* what is in them */
static uint32_t  grain, ngrains;
static uint64_t  background;

static uint64_t grain_at(uint32_t i) { uint64_t o = (uint64_t)i * grain; for (int k = 0; k < ROOMS; k++) { if (o < rooms[k].len) return rooms[k].at + o; o -= rooms[k].len; } return 0; }
static int by_address(const void *a, const void *b) { uint64_t x = ((const part_of_t *)a)->to, y = ((const part_of_t *)b)->to; return x < y ? -1 : x > y; }

/* Makes the next list out of `drawing`, and brings over what isn't there yet. */
static int menu_send(void) {
    enum { HEADS = 32768 };
    static uint32_t col[128], line[128], head[HEADS], where[(16 * 16 << 16) / 256];
    static uint64_t hash[sizeof where / sizeof *where];
    static errand_t list[ERRANDS];
    static part_of_t part[sizeof where / sizeof *where];
    if (a_row) return rows_send();
    const int w = across * 128;
    const uint32_t all = (uint32_t)((size_t)(across * down) << 16) / grain, words = grain / 4, next = fresh + 1;
    uint32_t np = 0, n = 0, done = 0;
    const int high_ = (int)tile_high(), k_ = 128 / high_, rows = down * k_;
    const size_t bytes = tile_bytes();
    for (uint32_t i = 0; i < 128; i++) { col[i] = lies(i, 0) / 4; line[i] = lies(0, i) / 4; }
    int same = fresh > 0;
    for (int ty = 0; ty < rows; ty++) for (int tx = 0; tx < across; tx++) {
        uint32_t *to = (uint32_t *)(void *)(tiles + (size_t)(ty * across + tx) * bytes);
        const uint32_t here = (lies((uint32_t)(tx + 1) * 128, 0) ^ lies(0, (uint32_t)(ty / k_ + 1) * 128)) / 4;
        for (int y = ty * high_; y < (ty + 1) * high_; y++) { const uint32_t *from = drawing + y * w + tx * 128; uint32_t l = line[y & 127] ^ here; for (int k = 0; k < 128; k++) { uint32_t *p = &to[col[k] ^ l], c = in_order(from[k]); if (*p != c) { same = 0; *p = c; } } }
    }
    if (same) return 0;

    enum { PLAIN_ONE = 0xffffffffu, NOWHERE = 0xfffffffeu };
    memset(head, 0, sizeof head);
    for (uint32_t i = 0; i < ngrains; i++) if (grains[i].last) { uint32_t h = (uint32_t)grains[i].hash & (HEADS - 1); while (head[h]) h = (h + 1) & (HEADS - 1); head[h] = i + 1; }
    for (uint32_t i = 0; i < all; i++) { /* what is there already? */
        const uint32_t *t = (const uint32_t *)(const void *)(tiles + (size_t)i * grain);
        uint64_t h = 0xcbf29ce484222325ull;
        uint32_t k = 1;
        while (k < words && t[k] == t[0]) k++;
        if (k == words) { where[i] = PLAIN_ONE; continue; }
        for (k = 0; k < words; k++) h = (h ^ t[k]) * 0x100000001b3ull;
        hash[i] = h ^= h >> 32;
        where[i] = NOWHERE;
        for (uint32_t q = (uint32_t)h & (HEADS - 1); head[q]; q = (q + 1) & (HEADS - 1)) {
            uint32_t g = head[q] - 1;
            if (grains[g].hash == h && !memcmp(kept_in + (size_t)g * grain, t, grain)) { where[i] = g; grains[g].last = next; break; }
        }
    }
    /* The rest goes where the oldest is. What is shown just now goes last: then a piece may look wrong for one picture. */
    uint32_t age = 0, g = 0, short_of = 0;
    for (uint32_t i = 0; i < all; i++) {
        if (where[i] != NOWHERE) continue;
        for (; age < 4; g = 0) {
            static const uint32_t old[] = { 3, 2, 1, 0 };
            while (g < ngrains && (grains[g].last == next || grains[g].last + old[age] > fresh)) g++;
            if (g < ngrains) break;
            age++;
        }
        if (age == 4) { short_of++; continue; }
        grains[g] = (grain_t){ hash[i], next };
        memcpy(kept_in + (size_t)g * grain, tiles + (size_t)i * grain, grain);
        part[np++] = (part_of_t){ grain_at(g), kept_in + (size_t)g * grain, grain };
        where[i] = g | 0x80000000u;
    }
    if (short_of) app_log("menu: no room for %u of %u pieces", short_of, all);

    /* First all of it in the colour of the background, then what is different. */
    const int row = (wide + 127) / 128;
    const uint32_t per_row = all / (uint32_t)rows, one_ = (uint32_t)bytes;
    background = in_order(drawing[0]);
    for (int i = 0; i < rows; i++) list[n++] = (errand_t){ background, (uint32_t)((i + k_) * row + 1) * one_, (uint32_t)across * one_ | E_FILL | (i + 1 == rows ? E_SYNC : 0) };
    for (uint32_t i = 0; i < all; i++) {
        if (where[i] == NOWHERE) continue;
        uint32_t first = ((i / per_row + (uint32_t)k_) * (uint32_t)row + 1) * one_, to = first + i % per_row * grain, v;
        uint64_t from;
        uint32_t what;
        if (where[i] == PLAIN_ONE) {
            memcpy(&v, tiles + (size_t)i * grain, 4);
            if (v == (uint32_t)background) continue;
            from = v;
            what = E_FILL;
        } else { from = grain_at(where[i] & 0x7fffffffu); what = where[i] & 0x80000000u ? E_NEW : 0; }
        errand_t *e = &list[n - 1];
        uint32_t len = e->what & E_BYTES;
        if (n > (uint32_t)rows && e->to + len == to && (e->what & E_FILL) == (what & E_FILL) && (what & E_FILL ? e->from == from : e->from + len == from)) { e->what = (e->what + grain) | (what & E_NEW); continue; }
        if (n == (by_chip ? most : ERRANDS)) { app_log("menu: too many pieces"); return -1; }
        list[n++] = (errand_t){ from, to, grain | what };
    }
    qsort(part, np, sizeof *part, by_address);
    for (int i = 0; i < 50 && !get(INSIDE(flushed), &done, 4) && done != fresh; i++) usleep(2000);
    const int k = next & 1;
    const part_of_t l = { shared_list[k], list, (uint32_t)(n * sizeof *list) };
    if (sys_write_parts(pid, part, (int)np) || sys_write_parts(pid, &l, 1) || put4(INSIDE(count) + (uint64_t)k * 4, n) || put4(INSIDE(fresh), next)) return -1;
    if (!fresh) app_log("menu: %u commands, %u pieces of %u bytes", n, np, grain);
    fresh = next;
    return 0;
}

static int menu_ready(box_t *x) {
    across = (8 * high + 1080) / 2160 < 4 ? 4 : (8 * high + 1080) / 2160;
    down = (9 * high + 1080) / 2160 < 5 ? 5 : (9 * high + 1080) / 2160;
    if (!screens || (wide + 127) / 128 < across + 2) return -1;
    if (a_row) {
        const size_t one_ = (size_t)(across * down) << 16;
        if (rows_memory(x, (2 * one_ + SYS_PAGE - 1) & ~(uint64_t)(SYS_PAGE - 1))) return -1;
        free(drawing); free(tiles);
        drawing = malloc(one_);
        tiles = calloc(3, one_); /* as it is now, and what is in each of the two */
        if (!item) item = malloc(ITEMS * sizeof *item);
        if (!drawing || !tiles || !item) { say("no memory for the menu"); return -1; }
        fresh = 0;
        rows_at[0] = x->room[0].at;
        rows_at[1] = rows_at[0] + one_;
        const uint32_t size[2] = { (uint32_t)across * 128, (uint32_t)down * 128 }, none[2] = { 0, 0 };
        return put(INSIDE(rows), rows_at, 16) || put(INSIDE(across), size, 8) || put(INSIDE(count), none, 8) || put4(INSIDE(fresh), 0) || put4(INSIDE(flushed), 0);
    }
    uint64_t room = 0, lo = ~0ull, hi = 0;
    if (!by_chip) { /* otherwise it is there already, with our commands */
        more = 0;
        if (order == PS5_TILES ? menu_memory(x) : rows_memory(x, WANTED)) return -1;
        memcpy(rooms, x->room, sizeof rooms);
    }
    for (int i = 0; i < ROOMS; i++) room += rooms[i].len;
    if (by_chip && room < 384 * KB) { say("the game has too little memory left for the menu"); return -1; }
    grain = room >= 2048 * KB ? 1024 : room >= 1280 * KB ? 512 : 256;
    if (high > 1440 && grain == 256 && (uint64_t)down * A_ROW > room) down = (int)(room / A_ROW); /* a shorter one */
    for (int i = 0; i < ROOMS; i++) if (rooms[i].len) { if (rooms[i].at < lo) lo = rooms[i].at; if (rooms[i].at + rooms[i].len > hi) hi = rooms[i].at + rooms[i].len; }
    ngrains = (uint32_t)(room / grain);
    free(drawing); free(tiles); free(grains); free(kept_in);
    drawing = malloc((size_t)(across * down) << 16);
    tiles = calloc(1, (size_t)(across * down) << 16);
    grains = calloc(ngrains, sizeof *grains);
    kept_in = malloc(room);
    if (!item) item = malloc(ITEMS * sizeof *item);
    if (!drawing || !tiles || !item || !grains || !kept_in) { say("no memory for the menu"); return -1; }
    fresh = 0;
    uint64_t span[2] = { lo, hi };
    return get(INSIDE(list), shared_list, 16) || put(INSIDE(from), span, 16) || put4(INSIDE(fresh), 0) || put4(INSIDE(flushed), 0);
}

static void menu_press(const menu_item_t *m, char *err, size_t cap) {
    int bad;
    if (m->page == MENU_TRAINER) { app_log("menu: the trainer is to stop"); trainer_leave(); return; }
    if (m->page == MENU_CHANGE) bad = patch_on(m->id, !m->on, err, cap) < 0;
    else if (m->page == MENU_CHEAT) bad = cheats_press(m->id, err, cap) < 0;
    else if (m->page == MENU_PLACE) { bad = places_press(m->id, err, cap) < 0; if (!bad && m->id >= 0) atomic_store(&menu_want, M_READY); } /* to see where one is */
    else bad = table_keep(m->id, !m->on, "", err, cap) < 0 && (m->on || table_hold(m->id, 1) < 0);
    if (!bad) *err = 0; /* it may be filled in all the same */
    app_log("menu: %s%s%s", m->name, bad ? ": " : ", ", bad ? err : m->button ? "done" : m->on ? "off" : "on");
}
static void menu_items(void) {
    items = patch_items(item, ITEMS);
    items += table_items(item + items, ITEMS - items);
    items += cheats_items(item + items, ITEMS - items);
    items += places_items(item + items, ITEMS - items);
    if (!trainer_menu_only()) return;
    if (items == ITEMS) items--;
    item[items++] = (menu_item_t){ .page = MENU_TRAINER, .id = 1, .able = 1, .button = 1, .name = "Stop this trainer", .note = "Puts everything back. To use it again, send the file again" };
}

/* Once in each round. Returns how long to rest after it, in ms. */
static int menu_step(box_t *x, uint32_t held) {
    static int64_t last, looked, until, moved;
    static uint32_t was;
    static char err[200];
    int want = atomic_load(&menu_want), now = atomic_load(&menu_is);
    int64_t t = now_ms();
    if (now == M_OFF && want > M_OFF) {
        now = menu_ready(x) ? M_FAILED : M_READY;
        if (now == M_READY) { say("the menu is ready: L1 and the touchpad open it"); sys_notify("The menu is ready\nL1 + touchpad"); }
        was = held;
    }
    if (now == M_FAILED) { atomic_store(&menu_is, want == M_OFF ? M_OFF : now); return 50; }
    if (now == M_READY && want != M_OFF) {
        int pressed = (held & OPENS) == OPENS && (was & OPENS) != OPENS;
        if (pressed || want == M_OPEN) {
            menu_items();
            menu_fresh();
            last = looked = moved = t;
            until = 0;
            *err = 0;
            menu_draw(drawing, across * 128, down * 128, held, 0, title, "", item, items);
            menu_draw(drawing, across * 128, down * 128, held, 0, title, "", item, items); /* it only knows its sizes after the first */
            uint32_t done = 0;
            int bad = menu_send();
            for (int i = 0; !bad && i < 100 && (get(INSIDE(flushed), &done, 4) || done != fresh); i++) usleep(2000);
            if (bad || done != fresh || put4(INSIDE(menu), 1)) { say("the menu couldn't be brought into the game"); now = M_FAILED; } else { now = M_OPEN; atomic_store(&menu_want, M_OPEN); app_log("menu: open"); }
        }
    } else if (now == M_OPEN) {
        int close = want != M_OPEN;
        if (t - looked >= 500) { menu_items(); looked = t; moved = t; }
        if (held != was || held) moved = t;
        if (!close && t - moved < 200) {
            int hit = menu_draw(drawing, across * 128, down * 128, held, (float)(t - last) / 1000, title, t < until ? err : "", item, items);
            static int drop;
            if (hit == -2) close = 1;
            else if (hit >= 0 && hit & MENU_DROP && (hit & 0xffff) < items) { /* asks once more */
                const menu_item_t *m = &item[hit & 0xffff];
                if (drop == m->id && t < until) { places_del(m->id); drop = 0; *err = 0; until = 0; menu_items(); }
                else { drop = m->id; snprintf(err, sizeof err, "Square once more deletes %.60s", m->name); until = t + 4000; }
                looked = moved = now_ms();
            }
            else if (hit >= 0 && hit < items) { menu_press(&item[hit], err, sizeof err); until = *err ? now_ms() + 5000 : 0; menu_items(); looked = moved = now_ms(); }
            if (!close && menu_send()) { say("the menu couldn't be brought into the game"); now = M_FAILED; put4(INSIDE(menu), 0); }
        }
        last = t;
        if (close) { put4(INSIDE(menu), 0); now = M_READY; app_log("menu: closed"); if (want == M_OPEN) atomic_store(&menu_want, M_READY); }
    }
    if (want == M_OFF && now == M_READY) now = M_OFF;
    was = held;
    atomic_store(&menu_is, now);
    return now == M_OPEN ? 8 : now == M_READY ? 16 : 50;
}

int overlay_menu(const char *what, char *err, size_t cap) {
    int want = !strcmp(what, "open") ? M_OPEN : !strcmp(what, "off") ? M_OFF : M_READY, rc = -1;
    pthread_mutex_lock(&lock);
    if (atomic_load(&is) != ON) snprintf(err, cap, "put it in first");
    else if (want && (!screens || !atomic_load(&frames))) snprintf(err, cap, "the game's screens weren't found, or its pictures don't come by here; see the Log");
    else if (want && menu_font_end - menu_font < 100) snprintf(err, cap, "this build has no menu");
    else { rc = 0; atomic_store(&menu_want, want); }
    pthread_mutex_unlock(&lock);
    return rc;
}

static void *run(void *a) {
    box_t x;
    (void)a;
    memset(&x, 0, sizeof x);
    if (begin(&x) == 0) {
        atomic_store(&is, ON);
        say("our code runs in the game");
        if (!TRAINER) sys_notify("memps is in the game");
        inside_t s, was;
        int64_t t = now_ms(), told = 0;
        uint32_t kept = 0;
        int ok = !get(memory, &was, offsetof(inside_t, list)), rest = 50;
        while (ok && !atomic_load(&stop) && sys_alive(pid)) {
            usleep((unsigned)rest * 1000);
            if (get(memory, &s, offsetof(inside_t, list))) break;
            atomic_store(&buttons, (int)s.buttons);
            atomic_store(&shown, (int)s.index);
            atomic_store(&drawn, (int)s.drawn);
            atomic_store(&left_out, (int)s.left_out);
            if (atomic_load(&job_is) == 1) { atomic_store(&job_is, 2); *job.err = 0; job.rc = work(job.code, job.n, job.b, job.n2, job.from, job.err, sizeof job.err); atomic_store(&job_is, 3); }
            rest = menu_step(&x, s.buttons);
            int64_t n = now_ms();
            if (n - told >= 200) { told = n; if (put4(INSIDE(kept), ++kept)) break; }
            if (n - t < 1000) continue;
            atomic_store(&beats, (int)((int64_t)(s.beats - was.beats) * 1000 / (n - t)));
            atomic_store(&pads, (int)((int64_t)(s.pads - was.pads) * 1000 / (n - t)));
            atomic_store(&frames, (int)((int64_t)(s.frames - was.frames) * 1000 / (n - t)));
            was = s;
            t = n;
        }
        atomic_store(&is, STOPPING);
        int alive = sys_alive(pid);
        for (int i = 0; i < 40 && alive && !atomic_load(&stop); i++) { usleep(50 * 1000); alive = sys_alive(pid); } /* a game that is ending can't be read any more, but is still there for a moment */
        say(undo(&x) ? "the pointers are put back, but our thread in the game doesn't end. Close the game and start it anew" : alive ? "taken out again" : "the game has ended");
    } else { /* what went wrong has been said */
        atomic_store(&is, STOPPING);
        undo(&x);
        if (atomic_load(&stop)) say("stopped");
    }
    atomic_store(&beats, 0);
    atomic_store(&pads, 0);
    atomic_store(&buttons, 0);
    atomic_store(&frames, 0);
    atomic_store(&box_on, 0);
    atomic_store(&drawn, 0);
    atomic_store(&left_out, 0);
    atomic_store(&menu_want, M_OFF);
    atomic_store(&menu_is, M_OFF);
    atomic_store(&is, OFF);
    return NULL;
}

int overlay_start(int p, const char *name, char *err, size_t cap) {
    int rc = -1;
    pthread_mutex_lock(&one);
    if (!p || !sys_alive(p)) snprintf(err, cap, "choose a game first");
    else if (watch_busy()) snprintf(err, cap, "wait until memps has found out who writes to the value");
    else if (atomic_load(&is) != OFF) snprintf(err, cap, "it is in the game already");
    else {
        if (started) pthread_join(worker, NULL);
        pid = p;
        box_at = memory = 0;
        screens = wide = high = 0;
        snprintf(title, sizeof title, "%s", name);
        if (TRAINER) menu_brand("Trainer");
        atomic_store(&menu_want, M_OFF);
        atomic_store(&menu_is, M_OFF);
        atomic_store(&stop, 0);
        atomic_store(&is, STARTING);
        started = pthread_create(&worker, NULL, run, NULL) == 0;
        if (started) rc = 0; else { atomic_store(&is, OFF); snprintf(err, cap, "no thread could be started"); }
    }
    pthread_mutex_unlock(&one);
    return rc;
}
void overlay_stop(void) { atomic_store(&stop, 1); }
void overlay_end(void) {
    pthread_mutex_lock(&one);
    atomic_store(&stop, 1);
    if (started) pthread_join(worker, NULL);
    started = 0;
    pthread_mutex_lock(&lock);
    *said = *through = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
}

void overlay_said(char *out, size_t cap) { pthread_mutex_lock(&lock); snprintf(out, cap, "%s", said); pthread_mutex_unlock(&lock); }
int overlay_is(int *see, int *menu) { *see = screens && atomic_load(&frames); *menu = atomic_load(&menu_is); return atomic_load(&is); }

char *overlay_json(size_t *len) {
    static const char *const words[] = { "off", "starting", "on", "stopping" };
    static const struct { uint32_t bit; const char *name; } B[] = { { 2, "L3" }, { 4, "R3" }, { 8, "Options" }, { 0x10, "Up" }, { 0x20, "Right" }, { 0x40, "Down" }, { 0x80, "Left" }, { 0x100, "L2" }, { 0x200, "R2" }, { 0x400, "L1" }, { 0x800, "R1" }, { 0x1000, "Triangle" }, { 0x2000, "Circle" }, { 0x4000, "Cross" }, { 0x8000, "Square" }, { 0x100000, "Touchpad" } };
    char *out = malloc(2048), s[700];
    if (!out) return NULL;
    uint32_t b = (uint32_t)atomic_load(&buttons);
    pthread_mutex_lock(&lock);
    json_str(s, sizeof s, said);
    int n = snprintf(out, 2048, "{\"state\":\"%s\",\"said\":\"%s\",\"through\":\"%s\",\"beats\":%d,\"pads\":%d,\"memory\":\"%llx\",\"frames\":%d,\"screens\":%d,\"width\":%d,\"height\":%d,\"box\":%s,\"drawn\":%d,\"left_out\":%d,\"menu\":\"%s\",\"buttons\":[", words[atomic_load(&is)], s, through, atomic_load(&beats), atomic_load(&pads), (unsigned long long)memory,
                     atomic_load(&frames), screens, wide, high, atomic_load(&box_on) ? "true" : "false", atomic_load(&drawn), atomic_load(&left_out), (const char *const[]){ "off", "ready", "open", "failed" }[atomic_load(&menu_is)]), k = 0;
    pthread_mutex_unlock(&lock);
    for (size_t i = 0; i < sizeof B / sizeof *B; i++) if (b & B[i].bit) n += snprintf(out + n, 2048 - (size_t)n, "%s\"%s\"", k++ ? "," : "", B[i].name);
    n += snprintf(out + n, 2048 - (size_t)n, "]}");
    *len = (size_t)n;
    return out;
}
