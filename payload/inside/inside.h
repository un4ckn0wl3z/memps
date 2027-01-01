/* What memps and its code in the game tell each other, in memory that both can reach. */
#pragma once
#include <stdint.h>

#define ERRANDS 6000
typedef struct { uint64_t from; uint32_t to, what; } errand_t; /* from: an address or a colour; to: in the screen; what: bytes, and */
#define E_FILL 0x80000000u
#define E_SYNC 0x40000000u      /* wait for all up to here */
#define E_NEW  0x20000000u      /* only just written, so it may still be in the processor's cache */
#define E_BYTES 0x03ffffffu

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

    /* The menu, as a list of what goes where in the screen: a colour for all that is plain, and for the rest small
     * pieces of the picture, which lie in memory that the graphics chip can read. There is little of that in a game.
     * memps makes the next list while the other one is shown. */
    uint64_t list[2];           /* of errand_t, in our own memory */
    uint32_t count[2];
    uint64_t from, to;          /* all pieces are between these */
    volatile uint32_t fresh;    /* memps: counts up when list [fresh & 1] is ready */
    volatile uint32_t flushed;  /* the module: this one is shown now */
    volatile uint32_t kept;     /* counts up as long as a memps looks after all this */
    volatile uint32_t menu;     /* memps: show it, and keep the controller for it */
    char     name[16];          /* what the system shall call the memory */

    /* A game for the PS4 that waits for the graphics chip itself and then only says which screen to show, and whose
     * screens are plain rows of points: here the processor puts the menu in, and nothing else is needed. */
    uint64_t submit;            /* the module: for sceVideoOutSubmitFlip, which is flip_real then */
    uint64_t rows[2];           /* the menu as it is, one picture after the other; which one: flushed & 1 */
    uint32_t row;               /* bytes from one row of the screen to the next. 0: not such a game */
    uint32_t left, top, across, down; /* where it goes, and how big it is, in points */
} inside_t;
