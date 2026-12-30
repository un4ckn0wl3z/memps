/* What code.c and find.c share. */
#pragma once
#include "app.h"
#include <stdatomic.h>
#include <Zydis/Zydis.h>

extern ZydisDecoder decoder;
void   code_ready(void);                 /* before the decoder is used */
map_t *code_areas(int pid, int *n);      /* what can run in the game's own modules; free it */
int    code_length(const uint8_t *b, size_t n);  /* of one instruction; 0: none */
int    code_text(uint64_t a, const uint8_t *b, size_t n, char *out, size_t cap); /* instructions, with ; between */
int    code_readable(int pid);
int    code_in(int pid, uint64_t a);     /* does a lie in the game's code? */
uint64_t code_first(int pid, const uint8_t *b, int n); /* where these bytes are first; 0: nowhere */
int    code_put(int pid, uint64_t a, const uint8_t *b, int len); /* 0, or -1 */
#define SWEEPERS 4
/* All code of the game in windows, by a few threads; each has its own `me`. In b are `own` bytes from a on
 * and a few more to look ahead, n in all. For decoding from end to end (`steps`): *carry is where in b the
 * next instruction begins, and what lies before `first` only serves to fall into step. NULL when all went well. */
typedef void (*sweep_fn)(void *me, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *carry, uint64_t first);
const char *code_sweep(int pid, int steps, sweep_fn fn, void *me[SWEEPERS], atomic_int *stop, atomic_ullong *done, atomic_ullong *total);
char  *code_rows(int pid, const uint64_t *a, int n, size_t *len); /* JSON array; free it */
