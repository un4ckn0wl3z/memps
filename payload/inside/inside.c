/* This runs inside the game. memps puts it there piece by piece (overlay.c): no file, no HEN, no debugger.
 *
 * It is built for no system in particular, as games and Linux call functions alike on this processor. What it
 * uses of the system stands below and is looked up in the game's own libraries when it is put there. */
#include "inside.h"

int pthread_create(void **thread, const void *attr, void *(*fn)(void *), void *arg);
int pthread_detach(void *thread);
int usleep(unsigned us);

static inside_t *me;

/* In the place of scePadReadState. It is on the game's own thread, so nothing slow may happen here. What the
 * buttons are stands first in what the controller says, for one state as for a row of them. */
static int pad(int handle, void *data, int n) {
    int r = ((int (*)(int, void *, int))me->pad_real)(handle, data, n);
    if (r >= 0 && data) me->buttons = *(const uint32_t *)data;
    me->pads++;
    return r;
}

/* ---------- the picture ---------- */

/* A list of commands for the graphics chip, as the system's library keeps it: where it begins and ends, and from
 * `up` to `down` what is free. */
typedef struct { uint32_t *begin, *end, *up, *down; } list_t;
#define DMA_DATA  0xc0055000u  /* 7 words: fill or copy, done by the command processor itself. No shader needed */
#define DMA_FILL  0xc0300000u  /* wait until it is done; the source is a number; the target goes over the L2 cache */
#define CACHES    0x2d388      /* write back and forget, as the game itself asks for it */

/* The commands for our box, behind those that made the picture and before the one that shows it. So it is in every
 * picture from the start, and can't flicker. */
static void draw(list_t *l, uint64_t screen) {
    uint32_t n = me->stripes * 7;
    void (*event)(list_t *, uint32_t, uint64_t) = (void (*)(list_t *, uint32_t, uint64_t))me->event;
    void (*acquire)(list_t *, uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t) = (void (*)(list_t *, uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t))me->acquire;
    event(l, 0xf, 0);  /* until all that is being drawn and computed is done */
    event(l, 0x10, 0);
    event(l, 7, 0);
    acquire(l, 0, 0, CACHES, screen, me->screen_bytes, 400);
    /* The library makes room, for more memory as well if need be, and puts a command there that does nothing. Ours
     * go in its place, but only if it is just what was asked for. */
    ((void (*)(list_t *, uint32_t))me->nop)(l, n);
    uint32_t *p = l->up - n;
    if (p < l->begin || (p[0] >> 30) != 3 || (p[0] >> 8 & 0xff) != 0x10 || (p[0] >> 16 & 0x3fff) + 2 != n) { me->left_out++; return; }
    for (uint32_t i = 0; i < me->stripes; i++, p += 7) {
        uint64_t to = screen + me->stripe[i].at;
        p[0] = DMA_DATA;
        p[1] = DMA_FILL;
        p[2] = me->colour;
        p[3] = 0;
        p[4] = (uint32_t)to;
        p[5] = (uint32_t)(to >> 32);
        p[6] = me->stripe[i].bytes;
    }
    acquire(l, 0, 0, CACHES, screen, me->screen_bytes, 400);
    me->drawn++;
}

/* In the place of sceAgcDcbSetFlip: the picture is finished, and this screen shall be shown next. */
static void *flip(list_t *l, uint32_t video, int index, uint32_t mode, int64_t arg) {
    me->index = (uint32_t)index;
    me->frames++;
    if (me->box && (uint32_t)index < me->screens && me->stripes && me->stripes <= STRIPES) draw(l, me->screen[index]);
    return ((void *(*)(list_t *, uint32_t, int, uint32_t, int64_t))me->flip_real)(l, video, index, mode, arg);
}

static void *life(void *a) {
    (void)a;
    me->state = INSIDE_RUNS;
    while (!me->stop) { me->beats++; usleep(16 * 1000); }
    me->state = INSIDE_ENDED;
    return 0;
}

__attribute__((visibility("default"))) int inside_start(inside_t *shared) {
    void *t = 0;
    me = shared;
    me->pad = (uint64_t)(uintptr_t)pad;
    me->flip = (uint64_t)(uintptr_t)flip;
    me->error = pthread_create(&t, 0, life, 0);
    if (me->error) { me->state = INSIDE_FAILED; return me->error; }
    pthread_detach(t);
    return 0;
}
