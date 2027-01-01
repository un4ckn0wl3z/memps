/* Code of one's own in the game: hook.c plans it, patch.c writes it. */
#pragma once
#include "app.h"

#include "asm.h"
#define PIECES     17  /* the place itself, and up to 16 gaps */
#define PIECE_LONG 640
typedef struct { uint64_t a; int len; uint8_t was[PIECE_LONG], now[PIECE_LONG]; } piece_t;

/* how "up":  the value that the instruction at a writes is only written when it isn't less than before
 *     "own": these bytes, and with `keep` the old instruction after them
 *     "asm": this code. `raw`: without keeping the flags for the game
 * taken: is something else planned for this place? Nothing is written. Returns how many pieces, the first
 * is the place itself, or -1. At most `most` of them; one
 * behind the last function may be `longest` bytes long. */
int hook_plan(int pid, uint64_t a, const char *how, const uint8_t *own, int nown, int keep, const asm_t *code, int ncode, int raw, int (*taken)(uint64_t from, uint64_t to), piece_t *out, int most, int longest, char *err, size_t cap);
/* Room for so many bytes behind the last function of the game, or 0. */
uint64_t hook_room(int pid, int need, int (*taken)(uint64_t from, uint64_t to));
