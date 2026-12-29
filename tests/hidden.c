/* payload/hidden.c: every way there and back, the fast search against the slow one, and how fast it is. */
#include "hidden.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static int failed;
static void check(const char *what, int ok) { if (!ok) { failed++; printf("FAILED %s\n", what); } }
static uint32_t seed = 7;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
int main(void) {
    enum { N = 1 << 20 };
    uint8_t *m = malloc(N + 8), *a = malloc(N), *b = malloc(N), was[8];
    for (int i = 0; i < N + 8; i++) m[i] = (uint8_t)rnd();
    /* as the game does it, written down from its code: rorx k, 11h; xor; and F; add 5; rol; rorx 10h */
    uint32_t key = 0x9e3779b9, k = key >> 17 | key << 15, v = 487392, x;
    how_t g = { 17, 5 }, h;
    memcpy(was + 4, &key, 4);
    hidden_write(was, g, v);
    memcpy(&x, was, 4);
    x ^= k; int n = (int)((k & 15) + 5); x = x << n | x >> (32 - n); x = x >> 16 | x << 16;
    check("the game's own steps give the number", x == v && hidden_read(was, g) == v);
    int same = 1, found = 1, two = 1;
    for (int r = 0; r <= HIDDEN_XOR; r++) for (int s = 0; s < HIDDEN_S; s++) {
        uint8_t p[8], q[8];
        how_t t = { r, s };
        x = rnd(); memcpy(p + 4, &x, 4); memcpy(q + 4, &x, 4);
        hidden_write(p, t, 488181); hidden_write(q, t, 487568);
        same &= hidden_read(p, t) == 488181;
        found &= hidden_is(p, 488181, NULL, 0, &h);
        two &= hidden_is(q, 487568, p, 488181, &h) && !hidden_is(q, 487569, p, 488181, &h) && !hidden_is(q, 487568, p, 488182, &h);
        memcpy(m + 2048 * (r * HIDDEN_S + s) + 4 * (r & 7), p, 8);
    }
    check("there and back", same); check("found again", found); check("over two numbers", two);
    for (uint32_t step = 1; step <= 4; step += 3) {
        uint32_t places = N / step - (step == 4 ? 1 : 7);
        uint64_t hits = 0;
        memset(a, 1, N);
        hidden_find(m, step, places, 488181, a);
        for (uint32_t i = 0; i < places; i++) { b[i] = (uint8_t)hidden_is(m + (size_t)i * step, 488181, NULL, 0, NULL); hits += a[i]; }
        check("the fast search finds the same as the slow one", !memcmp(a, b, places) && hits >= (HIDDEN_XOR + 1) * HIDDEN_S);
    }
    memset(m, 0, N); memset(a, 1, N); hidden_find(m, 4, N / 4, 0, a);
    check("nothing in empty memory", !memchr(a, 1, N / 4));
    for (int i = 0; i < N; i++) m[i] = (uint8_t)rnd();
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < 200; i++) { memset(a, 1, N / 4); hidden_find(m, 4, N / 4, 488181 + (uint32_t)i, a); }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    printf("%.2f GB a second\n", 200 * (double)N / 1e9 / ((double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9));
    free(m); free(a); free(b);
    printf("%d failed\n", failed);
    return failed > 0;
}
