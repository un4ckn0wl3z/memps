/* Assembly to bytes, for hooks and for changes in place. */
#pragma once
#include "app.h"

#define ASM_MAX 128 /* instructions */

/* One instruction. fix: where in it 4 bytes are that hold a distance, or -1. That leads to another one of
 * these (to, or the count: behind the last), or with to = -1 to the address target. */
typedef struct { uint8_t b[16]; int n, fix, to, old, line; uint64_t target; } asm_t;

/* Returns how many, or -1 and why. */
int asm_text(int pid, const char *text, asm_t *out, char *err, size_t cap);
/* Do the addresses in it lie in the same module as a, so that they still fit next time? 0, or -1 and why. */
int asm_reach(int pid, uint64_t a, const asm_t *c, int n, char *err, size_t cap);
/* The same as bytes that run at address a. Returns how many bytes. */
int asm_at(int pid, uint64_t a, const char *text, uint8_t *out, int room, char *err, size_t cap);
