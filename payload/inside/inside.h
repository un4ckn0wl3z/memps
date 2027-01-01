/* What memps and its code in the game tell each other, in memory that both can reach. */
#pragma once
#include <stdint.h>

#define INSIDE_MAGIC 0x32656469736e69ull
#define SCREENS 8
#define STRIPES 16
enum { INSIDE_NEW, INSIDE_RUNS, INSIDE_ENDED, INSIDE_FAILED };

typedef struct {
    uint64_t magic;
    uint64_t pad_real;          /* memps: what the game called before */
    uint64_t pad;               /* the module: what it shall call instead */
    uint64_t flip_real, flip;   /* the same for showing a finished picture */
    volatile uint32_t stop;     /* memps: end */
    volatile uint32_t state;
    volatile uint32_t beats;    /* goes up as long as our thread runs */
    volatile uint32_t pads;     /* how often the game has asked for the controller */
    volatile uint32_t buttons;  /* held now */
    int32_t  error;

    volatile uint32_t frames;   /* pictures the game has finished */
    volatile uint32_t index;    /* which of its screens the last one is in */
    /* memps: where the screens are, and what to fill in them before they are shown. Whole tiles only. */
    uint64_t screen[SCREENS], screen_bytes;
    uint32_t screens, colour;
    struct { uint32_t at, bytes; } stripe[STRIPES];
    uint32_t stripes;
    volatile uint32_t box;      /* draw them */
    uint64_t nop, event, acquire; /* sceAgcCbNop, sceAgcDcbEventWrite, sceAgcDcbAcquireMem */
    volatile uint32_t drawn, left_out;

    /* The menu: a picture in whole tiles, a row of them after the other, in memory that the graphics chip can read.
     * memps writes it from outside; the module gets it out of the processor's cache, then it may be shown. */
    uint64_t sheet;
    uint32_t across, down;      /* tiles */
    uint32_t place[STRIPES];    /* where each row of tiles goes in the screen */
    volatile uint32_t fresh;    /* memps: counts up when some tiles are new */
    volatile uint32_t flushed;  /* the module: up to here they are ready */
    volatile uint8_t  dirty[256]; /* memps: which */
    volatile uint32_t kept;     /* counts up as long as a memps looks after all this */
    volatile uint32_t menu;     /* memps: show it, and keep the controller for it */
    char     name[16];          /* what the system shall call the memory */
} inside_t;
