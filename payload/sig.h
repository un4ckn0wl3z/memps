/* Static places by the code around their uses, so that they are found again in another version of the game. */
#pragma once
#include "app.h"
#include "refs.h"

#define SIG_LONG 64
typedef struct {
    char     ver[17], mod[40]; /* where it is in which version */
    uint64_t off;
    int32_t  add;              /* the place, seen from the address in the instruction */
    uint8_t  len, disp, end, b[SIG_LONG], m[SIG_LONG]; /* where in the bytes the distance is, and where the instruction ends */
} sign_t;

void sig_open(const char *key);
void sig_close(void);
int  sig_add(const sign_t *s);                      /* 0, or -1: full, or there already */
int  sig_store(void);
int  sig_for(const char *ver, const char *mod, uint64_t off, sign_t *out, int max);
/* Makes them for these places, from their uses. Returns for how many. */
int  sig_make(int pid, const char *ver, const uint64_t *place, int n, const refs_t *r, atomic_int *stop, atomic_ullong *done, atomic_ullong *total);
/* Looks for them in the game that runs now; at[i]: the place now, 0 when it isn't clear. NULL when all went well. */
const char *sig_find(int pid, const sign_t *s, int n, uint64_t *at, atomic_int *stop, atomic_ullong *done, atomic_ullong *total);
void sig_text(const sign_t *s, char out[SIG_LONG * 2 + 1]);  /* 488b05????????4885c0 */
int  sig_parse(const char *t, sign_t *s);
