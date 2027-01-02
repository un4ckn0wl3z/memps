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

/* A picture has come. What is to be put in, if anything: the menu's list, or the box as one. */
static uint32_t due(int index, int way, errand_t box[STRIPES], const errand_t **e) {
    uint32_t k = me->flushed, n = 0;
    me->frames++;
    me->came[way]++;
    if ((uint32_t)index >= me->screens) return 0;
    me->index = (uint32_t)index;
    *e = box;
    if (me->menu && k) { *e = (const errand_t *)(uintptr_t)me->list[k & 1]; n = me->count[k & 1]; }
    else if (me->box && me->stripes <= STRIPES) for (; n < me->stripes; n++) { box[n].from = me->colour; box[n].to = me->stripe[n].at; box[n].what = me->stripe[n].bytes | E_FILL; }
    return n;
}

/* In the place of sceAgcDcbSetFlip: the picture is finished, and this screen shall be shown next. */
static void *flip(list_t *l, uint32_t video, int index, uint32_t mode, int64_t arg) {
    errand_t box[STRIPES];
    const errand_t *e;
    uint32_t n = due(index, BY_DCB, box, &e);
    if (n) draw(l, me->screen[index], e, n, e == box ? 0 : me->from, e == box ? 0 : me->to);
    return ((void *(*)(list_t *, uint32_t, int, uint32_t, int64_t))me->flip_real[BY_DCB])(l, video, index, mode, arg);
}

/* From the moment a screen is shown until the next one is, the game leaves it alone: it draws into another. So the one that
 * never changes meanwhile is the one that was shown. */
static void vote(int index) {
    enum { SPOTS = 512 };
    static uint64_t was[FOUND];
    static int before = -1;
    const uint64_t step = me->probe_bytes / SPOTS;
    for (uint32_t c = 0; c < me->probes && c < FOUND; c++) {
        uint64_t h = 1469598103934665603ull;
        for (uint64_t i = 0; i < SPOTS; i++) h = (h ^ *(const volatile uint32_t *)(uintptr_t)(me->probe[c] + ((i * step + i * 1028 % step) & ~3ull))) * 1099511628211ull;
        if (before >= 0 && h != was[c]) me->changed[before][c]++;
        was[c] = h;
    }
    if (before >= 0) me->shown[before]++;
    before = (uint32_t)index < SCREENS ? index : -1;
}

/* In the place of sceVideoOutSubmitFlip, for games that come by here with a picture that is finished. */
static int submit(int video, int index, uint32_t mode, int64_t arg) {
    errand_t box[STRIPES];
    const errand_t *e;
    if (me->probes) vote(index);
    uint32_t n = due(index, BY_SUBMIT, box, &e), k = me->flushed, menu = me->menu && k && me->rows[k & 1];
    if (n && me->hand) {
        for (; n; n--, e++) {
            void *d = (void *)(uintptr_t)(me->screen[index] + e->to);
            uint64_t c = (e->what & E_BYTES) / 8;
            if (e->what & E_FILL) __asm__ volatile("rep stosq" : "+D"(d), "+c"(c) : "a"(e->from << 32 | (uint32_t)e->from) : "memory");
            else { const void *s = (const void *)(uintptr_t)e->from; __asm__ volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(c) : : "memory"); }
        }
        __asm__ volatile("sfence" : : : "memory");
        me->drawn++;
    } else if ((uint32_t)index < me->screens && me->row) {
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
    return ((int (*)(int, int, uint32_t, int64_t))me->flip_real[BY_SUBMIT])(video, index, mode, arg);
}

/* ---------- PS4 games that leave it all to the graphics chip ---------- */

#define TOKEN     64           /* words at the end of the last list, which the system makes into the command to show it */
#define OP(w)     ((w) >> 8 & 0xff)
#define WORDS(w)  (((w) >> 16 & 0x3fff) + 2)
#define PS4_FILL  0x44004000u  /* as a PS4 game's own library does it: a number, or from memory; straight to memory */
#define PS4_COPY  0x04004000u
#define PS4_CACHES 0x02c43fc0u /* all that was drawn is in memory, and nothing old is left in the caches */
#define REG_COLOR 0x318        /* CB_COLOR0_BASE, PITCH, SLICE, VIEW, INFO and ATTRIB, as an offset in its block */

static int token(const uint32_t *t) { return t[0] == 0xc03e1000u && t[1] >= 0x68750777u && t[1] <= 0x68750781u; }

/* Which picture is drawn into last, of those that can be shown: 32 bits a point, in rows or in the tiles for a screen. */
static void drawn(uint32_t n, uint32_t *const *list, const uint32_t *bytes, uint32_t last[6]) {
    uint32_t r[6] = { 0 };
    uint64_t label = 0;
    for (uint32_t i = 0; i < n; i++) for (const uint32_t *p = list[i], *end = p + bytes[i] / 4; p < end;) {
        uint32_t w = *p, kind = w >> 30;
        if (kind == 2 || w == 0xffff1000u) { p++; continue; }
        if (kind != 3 || WORDS(w) > end - p) break;
        if (w == 0xc0053c00u && p[1] == 0x13 && !p[4] && p[5] == 0xffffffffu) label = (uint64_t)p[3] << 32 | p[2]; /* until it is 0 */
        if (OP(w) == 0x69) {
            uint32_t hit = 0;
            for (uint32_t k = 2; k < WORDS(w); k++) { uint32_t q = (p[1] & 0xffff) + k - 2 - REG_COLOR; if (q < 6) { r[q] = p[k]; hit = 1; } }
            if (hit && r[0] && !r[3] && (r[4] >> 2 & 31) == 10 && ((r[5] & 31) == 8 || (r[5] & 31) == 10) && (r[1] & 0x7ff) >= 1280 / 8 - 1) {
                for (int k = 0; k < 6; k++) last[k] = r[k];
                for (int f = 0; me->watch && f < FOUND; f++) {
                    if (me->found[f].times && me->found[f].reg[0] != r[0]) continue;
                    for (int k = 0; k < 6; k++) me->found[f].reg[k] = r[k];
                    me->found[f].label = label;
                    me->found[f].times++;
                    break;
                }
            }
        }
        p += WORDS(w);
    }
}
static void learn(uint32_t n, uint32_t *const *list, const uint32_t *bytes, int index) {
    uint32_t last[6] = { 0 };
    drawn(n, list, bytes, last);
    if (!last[0] || (uint32_t)index >= SCREENS) return;
    int same = 1;
    for (int k = 0; k < 6; k++) { same &= me->seen[index].reg[k] == last[k]; me->seen[index].reg[k] = last[k]; }
    me->seen[index].times = same ? me->seen[index].times + 1 : 1;
}

/* In the place of sceGnmSubmitCommandBuffers, and of the one ForWorkload, while memps looks for the screens. */
typedef int only_t(uint32_t, uint32_t **, uint32_t *, uint32_t **, uint32_t *);
typedef int only_load_t(uint64_t, uint32_t, uint32_t **, uint32_t *, uint32_t **, uint32_t *);
static int only(uint32_t n, uint32_t **list, uint32_t *bytes, uint32_t **list2, uint32_t *bytes2) {
    uint32_t last[6];
    if (me->watch && n && n <= 64) drawn(n, list, bytes, last);
    return ((only_t *)me->flip_real[BY_SEND])(n, list, bytes, list2, bytes2);
}
static int only_load(uint64_t load, uint32_t n, uint32_t **list, uint32_t *bytes, uint32_t **list2, uint32_t *bytes2) {
    uint32_t last[6];
    if (me->watch && n && n <= 64) drawn(n, list, bytes, last);
    return ((only_load_t *)me->flip_real[BY_SEND_LOAD])(load, n, list, bytes, list2, bytes2);
}

/* Our commands, and behind them the game's last ones, without which nothing would be shown. */
static uint32_t commands(uint32_t *c, uint64_t screen, const errand_t *e, uint32_t n, const uint32_t *tok, uint64_t done, uint32_t number) {
    static const uint32_t FIRST[] = { 0xc0004600u, 0x410, 0xc0004600u, 0x407, /* until all that is being drawn and computed is done */
                                      0xc0055800u, PS4_CACHES, 0xffffffffu, 0, 0, 0, 10 };
    uint32_t *p = c;
    for (uint32_t i = 0; i < sizeof FIRST / 4; i++) *p++ = FIRST[i];
    for (uint32_t i = 0; i < n; i++, p += 7) {
        uint64_t t = screen + e[i].to;
        p[0] = DMA_DATA;
        p[1] = (e[i].what & E_FILL ? PS4_FILL : PS4_COPY) | (e[i].what & E_SYNC || i + 1 == n ? DMA_WAIT : 0);
        p[2] = (uint32_t)e[i].from;
        p[3] = (uint32_t)(e[i].from >> 32);
        p[4] = (uint32_t)t;
        p[5] = (uint32_t)(t >> 32);
        p[6] = e[i].what & E_BYTES;
    }
    *p++ = 0xc0033700u; /* say that we are through */
    *p++ = 0x500;
    *p++ = (uint32_t)done;
    *p++ = (uint32_t)(done >> 32);
    *p++ = number;
    for (int i = 0; i < TOKEN; i++) *p++ = tok[i];
    for (uint64_t a = (uint64_t)(uintptr_t)c & ~63ull; a < (uint64_t)(uintptr_t)p; a += 64) __asm__ volatile("clflush %0" : : "m"(*(const char *)(uintptr_t)a));
    __asm__ volatile("mfence" : : : "memory");
    return (uint32_t)(p - c);
}

typedef int sent_t(uint32_t, uint32_t **, uint32_t *, uint32_t **, uint32_t *, int, int, uint32_t, int64_t);
typedef int sent_load_t(uint64_t, uint32_t, uint32_t **, uint32_t *, uint32_t **, uint32_t *, int, int, uint32_t, int64_t);
#define MOST 16
static int send(int way, uint64_t load, uint32_t n, uint32_t **list, uint32_t *bytes, uint32_t **list2, uint32_t *bytes2, int video, int index, uint32_t mode, int64_t arg) {
    static uint32_t number[SCREENS], waits;
    uint32_t *l[MOST + 1], b[MOST + 1], *l2[MOST + 1], b2[MOST + 1];
    errand_t box[STRIPES];
    const errand_t *e;
    uint32_t k = due(index, way, box, &e);
    if (me->learn && n && n <= 64) { me->learn--; learn(n, list, bytes, index); }
    if (k && me->cmd[index]) {
        volatile uint32_t *done = (volatile uint32_t *)(uintptr_t)(me->cmd[index] + me->cmd_bytes - 64);
        if (!n || n > MOST || bytes[n - 1] < TOKEN * 4 || !token(list[n - 1] + bytes[n - 1] / 4 - TOKEN) || (k * 7 + TOKEN + 32) * 4 > me->cmd_bytes - 64) me->left_out++;
        else if (*done != number[index] && waits < 20) { waits++; me->late++; me->left_out++; } /* still being read */
        else {
            waits = 0;
            for (uint32_t i = 0; i < n; i++) { l[i] = list[i]; b[i] = bytes[i]; l2[i] = list2 ? list2[i] : 0; b2[i] = bytes2 ? bytes2[i] : 0; }
            b[n - 1] -= TOKEN * 4;
            const uint32_t *tok = list[n - 1] + b[n - 1] / 4;
            if (b[n - 1]) { l2[n] = 0; b2[n] = 0; n++; }
            l[n - 1] = (uint32_t *)(uintptr_t)me->cmd[index];
            b[n - 1] = commands(l[n - 1], me->screen[index], e, k, tok, (uint64_t)(uintptr_t)done, ++number[index]) * 4;
            list = l;
            bytes = b;
            if (list2) list2 = l2;
            if (bytes2) bytes2 = b2;
            me->drawn++;
        }
    }
    if (way == BY_GNM) return ((sent_t *)me->flip_real[way])(n, list, bytes, list2, bytes2, video, index, mode, arg);
    return ((sent_load_t *)me->flip_real[way])(load, n, list, bytes, list2, bytes2, video, index, mode, arg);
}
/* In the place of sceGnmSubmitAndFlipCommandBuffers, and of the one ForWorkload. */
static int gnm(uint32_t n, uint32_t **list, uint32_t *bytes, uint32_t **list2, uint32_t *bytes2, int video, int index, uint32_t mode, int64_t arg) { return send(BY_GNM, 0, n, list, bytes, list2, bytes2, video, index, mode, arg); }
static int gnm_load(uint64_t load, uint32_t n, uint32_t **list, uint32_t *bytes, uint32_t **list2, uint32_t *bytes2, int video, int index, uint32_t mode, int64_t arg) { return send(BY_GNM_LOAD, load, n, list, bytes, list2, bytes2, video, index, mode, arg); }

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
    me->flip[BY_DCB] = (uint64_t)(uintptr_t)flip;
    me->flip[BY_SUBMIT] = (uint64_t)(uintptr_t)submit;
    me->flip[BY_GNM] = (uint64_t)(uintptr_t)gnm;
    me->flip[BY_GNM_LOAD] = (uint64_t)(uintptr_t)gnm_load;
    me->flip[BY_SEND] = (uint64_t)(uintptr_t)only;
    me->flip[BY_SEND_LOAD] = (uint64_t)(uintptr_t)only_load;
    me->error = pthread_create(&t, 0, life, 0);
    if (me->error) { me->state = INSIDE_FAILED; return me->error; }
    pthread_detach(t);
    return 0;
}
