/* What code.c and find.c share. */
#pragma once
#include "app.h"
#include <Zydis/Zydis.h>

extern ZydisDecoder decoder;
void   code_ready(void);                 /* before the decoder is used */
map_t *code_areas(int pid, int *n);      /* what can run in the game's own modules; free it */
int    code_length(const uint8_t *b, size_t n);  /* of one instruction; 0: none */
int    code_text(uint64_t a, const uint8_t *b, size_t n, char *out, size_t cap); /* instructions, with ; between */
int    code_in(int pid, uint64_t a);     /* does a lie in the game's code? */
uint64_t code_first(int pid, const uint8_t *b, int n); /* where these bytes are first; 0: nowhere */
char  *code_rows(int pid, const uint64_t *a, int n, size_t *len); /* JSON array; free it */
