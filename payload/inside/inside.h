/* What memps and its code in the game tell each other, in memory that both can reach. */
#pragma once
#include <stdint.h>

#define INSIDE_MAGIC 0x31656469736e69ull
enum { INSIDE_NEW, INSIDE_RUNS, INSIDE_ENDED, INSIDE_FAILED };

typedef struct {
    uint64_t magic;
    uint64_t pad_real;          /* memps: what the game called before */
    uint64_t pad;               /* the module: what it shall call instead */
    volatile uint32_t stop;     /* memps: end */
    volatile uint32_t state;
    volatile uint32_t beats;    /* goes up as long as our thread runs */
    volatile uint32_t pads;     /* how often the game has asked for the controller */
    volatile uint32_t buttons;  /* held now */
    int32_t  error;
} inside_t;
