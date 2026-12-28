/* What code.c and find.c share. */
#pragma once
#include "app.h"
#include <Zydis/Zydis.h>

extern ZydisDecoder decoder;
void   code_ready(void);                 /* before the decoder is used */
map_t *code_areas(int pid, int *n);      /* what can run in the game's own modules; free it */
char  *code_rows(int pid, const uint64_t *a, int n, size_t *len); /* JSON array; free it */
