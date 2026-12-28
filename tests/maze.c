/* A "game" for pointer paths. Its one true way to `value` has argv[1] pointers. With argv[2]
 * "decoys", 40 more static pointers lead there today; with "elsewhere", to something else.
 * "crowd" and "crowd2" do the same with 3000 of them, so the true way isn't among the best 256.
 * With "lib" it begins in libgame.so.
 * With "boxed" it begins in a place that the code only hands on to a function.
 * With "hidden" the first pointer is scrambled, so there is no way at all. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef struct node { char a[72]; struct node *next; int value; char b[900]; } node_t;
static struct { long x[7]; node_t *first; uintptr_t scrambled; int *decoy[40]; int fixed; int *crowd[3000]; } game = { .fixed = 424242 };
/* The code goes the way with 3 pointers, and never one from the crowd. */
__attribute__((noinline, optimize("O1"))) int follow(void) { return game.first->next->next->value; }
/* A static place that the code only names with lea and hands on. */
static node_t *box;
__attribute__((noinline, optimize("O1"))) void put(node_t **where, node_t *n) { *where = n; }
/* Each in the middle of a block, so that no pointer leads there by chance. */
static void *some(size_t n) { for (int i = rand() % 9; i >= 0; i--) if (!malloc((size_t)rand() % 3000 + 16)) exit(1); return (char *)calloc(1, n + (1 << 16)) + (1 << 15); }
int *lib_fixed(void);
void **lib_first(void);
int main(int argc, char **argv) {
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t); srand((unsigned)t.tv_nsec);
    int depth = atoi(argv[1]); const char *how = argc > 2 ? argv[2] : "";
    static node_t *n[8];
    for (int i = 0; i < depth; i++) { n[i] = some(sizeof(node_t)); if (i) n[i - 1]->next = n[i]; }
    if (!strcmp(how, "hidden")) n[depth - 1] = (node_t *)((char *)some(1 << 20) + (1 << 19)); /* no neighbours */
    if (!strcmp(how, "big")) memset(malloc(400 << 20), 1, 400 << 20);
    node_t *last = n[depth - 1]; last->value = 777001;
    if (!strcmp(how, "hidden")) { game.scrambled = (uintptr_t)n[0] ^ 0x5555555555555555; for (int i = 0; i < 8; i++) n[i] = 0; }
    else if (!strcmp(how, "lib")) *lib_first() = n[0]; /* only the library knows the way */
    else if (!strcmp(how, "boxed")) put(&box, n[0]);
    else game.first = n[0];
    node_t *other = some(sizeof *other); other->value = 5;
    for (int i = 0; i < 40 && *how; i++) game.decoy[i] = !strcmp(how, "decoys") ? &last->value : !strcmp(how, "elsewhere") ? &other->value : 0;
    for (int i = 0; i < 3000 && !strncmp(how, "crowd", 5); i++) game.crowd[i] = how[5] ? &other->value : &last->value; /* more than can vote */
    for (int i = 1; i < 8; i++) n[i] = 0;  /* the test's own array must not be a way */
    n[0] = 0;
    printf("%lx %lx %lx\n", (unsigned long)&last->value, (unsigned long)&game.fixed, (unsigned long)lib_fixed()); fflush(stdout);
    if (argc > 9) return follow();
    for (int c; (c = getchar()) != EOF;) { if (c == 'm') { /* a new level: everything moves */
        node_t *f = some(sizeof *f); *f = *game.first; memset(game.first, 0, sizeof *f); game.first = f; node_t *e = f; while (e->next) e = e->next; printf("%lx\n", (unsigned long)&e->value); fflush(stdout); } }
}
