/* From a value to the functions that change it: along the value's own way over pointers, through the game's code. */
#pragma once
#include "code.h"

#define BUDDY_STEPS 7
/* A way: a static place, then n times follow and add. live[t]: what the pointer after t steps is now. */
typedef struct { uint64_t start; int n; int32_t off[BUDDY_STEPS]; uint64_t live[BUDDY_STEPS + 1]; int size, flt; } buddy_way_t;
typedef size_t (*buddy_read_fn)(void *me, uint64_t a, void *b, size_t n);

/* 1. Once for all: where functions begin, who calls whom, who uses the static places. One for each thread. */
typedef struct buddy_part buddy_part_t;
buddy_part_t *buddy_part(const uint64_t *starts, const int32_t *via, int n);
void buddy_window(buddy_part_t *p, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *carry, uint64_t first);
void buddy_free(buddy_part_t *p);
typedef struct buddy_map buddy_map_t;
buddy_map_t *buddy_map(buddy_part_t *const *p, int parts); /* takes all out of the parts; NULL: out of memory */
void buddy_map_free(buddy_map_t *m);
uint32_t buddy_functions(const buddy_map_t *m);

/* 2. For a way: the functions that get the object, and which of them change the value. */
enum { B_WRITES = 1, B_OLD = 2, B_LESS = 4, B_AMOUNT = 8, B_USES = 16, B_ZERO = 32, B_LIMIT = 64, B_PART = 128, B_GUESS = 256 };
typedef struct {
    uint64_t f, at;        /* the function; the instruction that writes, or that calls the next one */
    uint64_t next;         /* on the way to the one that writes; 0 when this one does */
    int      arg, t;       /* its argument (0 rdi, 1 rsi, 2 rdx, 3 rcx, 4 r8, 5 r9; -1: none) is the pointer after t steps... */
    int32_t  rel;          /* ...so that the next step of the way, or the value, is this far behind it */
    int      amount;       /* which argument says how much: 0 to 3 xmm, 4 to 9 rdi to r9; -1 */
    int      signs, level, callers, points;
} buddy_t;
int buddy_find(const buddy_map_t *m, const buddy_way_t *w, buddy_read_fn read, void *me, atomic_int *stop, buddy_t *out, int max, int *looked);
