/* Whole numbers that a game keeps scrambled, so that they can't be found as they are. */
#pragma once
#include <stdint.h>
#include <stddef.h>

/* 8 bytes: the scrambled number, then its key. Two small numbers r and s say how; the compiler has put them into
 * the code, and they differ from one variable to the next:
 *     k      = ror(key, r)
 *     number = rol(rol(data ^ k, 16), (k & 15) + s)
 * That is one engine's way. Far more common, and tried as well: number = data ^ key, side by side in either order.
 * As this is the same both ways round, the first 4 bytes count as the data. It has r = HIDDEN_XOR. */
#define HIDDEN_XOR 32
#define HIDDEN_S 9 /* s is less than this */
typedef struct { int r, s; } how_t;

uint32_t hidden_read(const uint8_t *p, how_t h);
void     hidden_write(uint8_t *p, how_t h, uint32_t v); /* with the key that is there */
/* Is there a way in which these 8 bytes are v, and (unless old is NULL) those are was? 1 and the first such way. */
int      hidden_is(const uint8_t *p, uint32_t v, const uint8_t *old, uint32_t was, how_t *h);
/* hit[i] stays 1 only where the 8 bytes at i*step can be v. */
void     hidden_find(const uint8_t *p, uint32_t step, uint32_t n, uint32_t v, uint8_t *hit);
