/* Which ways to a value does the game's own code take? */
#pragma once
#include "app.h"
#include "code.h"

typedef struct { uint64_t start; int n; int32_t off[PATH_MAX_STEPS]; } refs_way;
typedef struct { uint64_t at; int32_t add; } ref_t; /* the instruction, and how far behind the address it names the static place lies */
typedef struct refs refs_t;

refs_t *refs_new(int ways);
void    refs_want(refs_t *r, const refs_way *w);
const char *refs_look(refs_t *r, int pid, atomic_int *stop, atomic_ullong *done, atomic_ullong *total);
int     refs_seen(const refs_t *r, const refs_way *w);           /* how many of its n + 1 links are in the code */
int     refs_to(const refs_t *r, uint64_t start, ref_t out[8]);
void    refs_free(refs_t *r);
