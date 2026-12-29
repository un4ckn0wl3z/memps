/* A game that keeps its money scrambled, in both ways that payload/hidden.c knows. The plain number is only shown. */
#include "hidden.h"
#include <stdio.h>
#include <string.h>
static uint8_t safe[2][8] = { { 1, 2, 3, 4, 0xb9, 0x79, 0x37, 0x9e }, { 1, 2, 3, 4, 0x15, 0x7c, 0x4a, 0x7f } };
int main(void) {
    char l[32];
    unsigned v;
    printf("%p %p\n", (void *)safe[0], (void *)safe[1]);
    fflush(stdout);
    while (fgets(l, sizeof l, stdin)) {
        if (sscanf(l, "%u", &v) == 1) { hidden_write(safe[0], (how_t){ 17, 5 }, v); hidden_write(safe[1], (how_t){ HIDDEN_XOR, 0 }, v); }
        printf("%u %u\n", hidden_read(safe[0], (how_t){ 17, 5 }), hidden_read(safe[1], (how_t){ HIDDEN_XOR, 0 }));
        fflush(stdout);
    }
    return 0;
}
