/* This runs inside the game. memps puts it there piece by piece (overlay.c): no file, no HEN, no debugger.
 *
 * It is built for no system in particular, as games and Linux call functions alike on this processor. What it
 * uses of the system stands below and is looked up in the game's own libraries when it is put there. */
#include "inside.h"

int pthread_create(void **thread, const void *attr, void *(*fn)(void *), void *arg);
int pthread_detach(void *thread);
int usleep(unsigned us);

static inside_t *me;
static int quiet;
#define OPENS 0x100400u

/* In the place of scePadReadState. It is on the game's own thread, so nothing slow may happen here. What the
 * buttons are stands first in what the controller says, for one state as for a row of them. */
static int pad(int handle, void *data, int n) {
    int r = ((int (*)(int, void *, int))me->pad_real)(handle, data, n);
    if (r >= 0 && data) {
        uint8_t *d = data;
        uint32_t b = *(const uint32_t *)data;
        me->buttons = b;
        if (me->menu) quiet = 1;
        else if (!(b & 0xffffff)) quiet = 0; /* what closed the menu is for the game again only when it was let go */
        if (quiet) { *(uint32_t *)data = 0; d[4] = d[5] = d[6] = d[7] = 0x80; d[8] = d[9] = 0; } /* sticks in the middle, L2 and R2 */
        else if ((b & OPENS) == OPENS) *(uint32_t *)data = b & ~(uint32_t)0x100000; /* L1 and the touchpad open the menu */
    }
    me->pads++;
    return r;
}

/* ---------- the picture ---------- */

/* A list of commands for the graphics chip, as the system's library keeps it: where it begins and ends, and from
 * `up` to `down` what is free. */
typedef struct { uint32_t *begin, *end, *up, *down; } list_t;
#define DMA_DATA  0xc0055000u  /* 7 words: fill or copy, done by the command processor itself. No shader needed */
#define DMA_FILL  0x40300000u  /* the source is a number; the target goes over the L2 cache */
#define DMA_COPY  0x60300000u  /* the same, from memory */
#define DMA_WAIT  0x80000000u  /* until it is done */
#define CACHES    0x2d388      /* write back and forget, as the game itself asks for it */
#define AT_ONCE   64

/* The commands for our box or menu, behind those that made the picture and before the one that shows it. So it is in
 * every picture from the start, and can't flicker. */
static void draw(list_t *l, uint64_t screen, const errand_t *e, uint32_t n, uint64_t from, uint64_t to) {
    void (*event)(list_t *, uint32_t, uint64_t) = (void (*)(list_t *, uint32_t, uint64_t))me->event;
    void (*nop)(list_t *, uint32_t) = (void (*)(list_t *, uint32_t))me->nop;
    void (*acquire)(list_t *, uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t) = (void (*)(list_t *, uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t))me->acquire;
    event(l, 0xf, 0);  /* until all that is being drawn and computed is done */
    event(l, 0x10, 0);
    event(l, 7, 0);
    acquire(l, 0, 0, CACHES, screen, me->screen_bytes, 400);
    if (to > from) acquire(l, 0, 0, CACHES, from, to - from, 400);
    for (uint32_t i = 0; i < n;) {
        uint32_t k = n - i < AT_ONCE ? n - i : AT_ONCE, words = k * 7;
        /* The library makes room, for more memory as well if need be, and puts a command there that does nothing. Ours
         * go in its place, but only if it is just what was asked for. */
        nop(l, words);
        uint32_t *p = l->up - words;
        if (p < l->begin || (p[0] >> 30) != 3 || (p[0] >> 8 & 0xff) != 0x10 || (p[0] >> 16 & 0x3fff) + 2 != words) { me->left_out++; break; }
        for (; k; k--, i++, p += 7) {
            uint64_t t = screen + e[i].to;
            p[0] = DMA_DATA;
            p[1] = (e[i].what & E_FILL ? DMA_FILL : DMA_COPY) | (e[i].what & E_SYNC || i + 1 == n ? DMA_WAIT : 0);
            p[2] = (uint32_t)e[i].from;
            p[3] = (uint32_t)(e[i].from >> 32);
            p[4] = (uint32_t)t;
            p[5] = (uint32_t)(t >> 32);
            p[6] = e[i].what & E_BYTES;
        }
    }
    acquire(l, 0, 0, CACHES, screen, me->screen_bytes, 400);
    me->drawn++;
}

/* In the place of sceAgcDcbSetFlip: the picture is finished, and this screen shall be shown next. */
static void *flip(list_t *l, uint32_t video, int index, uint32_t mode, int64_t arg) {
    me->index = (uint32_t)index;
    me->frames++;
    if ((uint32_t)index < me->screens) {
        uint32_t k = me->flushed;
        if (me->menu && k) draw(l, me->screen[index], (const errand_t *)(uintptr_t)me->list[k & 1], me->count[k & 1], me->from, me->to);
        else if (me->box && me->stripes && me->stripes <= STRIPES) {
            errand_t e[STRIPES];
            for (uint32_t i = 0; i < me->stripes; i++) { e[i].from = me->colour; e[i].to = me->stripe[i].at; e[i].what = me->stripe[i].bytes | E_FILL; }
            draw(l, me->screen[index], e, me->stripes, 0, 0);
        }
    }
    return ((void *(*)(list_t *, uint32_t, int, uint32_t, int64_t))me->flip_real)(l, video, index, mode, arg);
}

/* In the place of sceVideoOutSubmitFlip, for games that come by here with a picture that is finished. */
static int submit(int video, int index, uint32_t mode, int64_t arg) {
    me->frames++;
    if ((uint32_t)index < me->screens && me->row) {
        uint32_t k = me->flushed, menu = me->menu && k && me->rows[k & 1];
        me->index = (uint32_t)index;
        if (menu || me->box) {
            const uint32_t w = menu ? me->across : 512, h = menu ? me->down : 256;
            char *to = (char *)(uintptr_t)me->screen[index] + (uint64_t)me->top * me->row + me->left * 4;
            const char *from = (const char *)(uintptr_t)me->rows[k & 1];
            for (uint32_t y = 0; y < h; y++, to += me->row) {
                void *d = to;
                uint64_t n = w / 2;
                if (menu) { const void *s = from + (uint64_t)y * w * 4; __asm__ volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(n) : : "memory"); }
                else __asm__ volatile("rep stosq" : "+D"(d), "+c"(n) : "a"((uint64_t)me->colour << 32 | me->colour) : "memory");
            }
            __asm__ volatile("sfence" : : : "memory"); /* out of the processor before the picture is shown */
            me->drawn++;
        }
    }
    return ((int (*)(int, int, uint32_t, int64_t))me->flip_real)(video, index, mode, arg);
}

/* memps writes through the processor's cache, and the graphics chip doesn't look there. */
static void flush(void) {
    uint32_t now = me->fresh;
    if (now == me->flushed) return;
    const errand_t *e = (const errand_t *)(uintptr_t)me->list[now & 1];
    for (uint32_t i = 0; i < me->count[now & 1]; i++) {
        if (!(e[i].what & E_NEW)) continue;
        for (uint64_t a = e[i].from & ~63ull, z = e[i].from + (e[i].what & E_BYTES); a < z; a += 64) __asm__ volatile("clflush %0" : : "m"(*(const char *)(uintptr_t)a));
    }
    __asm__ volatile("mfence" : : : "memory");
    me->flushed = now;
}

static void *life(void *a) {
    (void)a;
    me->state = INSIDE_RUNS;
    while (!me->stop) { me->beats++; flush(); usleep(me->menu || me->fresh != me->flushed ? 4000 : 16 * 1000); }
    me->state = INSIDE_ENDED;
    return 0;
}

__attribute__((visibility("default"))) int inside_start(inside_t *shared) {
    void *t = 0;
    me = shared;
    me->pad = (uint64_t)(uintptr_t)pad;
    me->flip = (uint64_t)(uintptr_t)flip;
    me->submit = (uint64_t)(uintptr_t)submit;
    me->error = pthread_create(&t, 0, life, 0);
    if (me->error) { me->state = INSIDE_FAILED; return me->error; }
    pthread_detach(t);
    return 0;
}
