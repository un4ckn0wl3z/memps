/* Like a real game: one value that goes down now and then, on a page that other threads write to all the time. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static struct { volatile int ammo; volatile int busy[4000]; } page __attribute__((aligned(16384))) = { 5000, { 0 } };
/* Gaps for a hook, as in target.c. */
__asm__(".text\n.balign 16\n.rept 24\nret\n.fill 15, 1, 0xcc\n.endr\n"
        /* Five bytes in one instruction, within eight at a multiple of eight. */
        "hot: movl $1, %eax\naddl %eax, (%rdi)\nret\n.fill 7, 1, 0xcc\n");
void hot(volatile int *n);
static void *writer(void *a) { for (int i = (int)(intptr_t)a;; hot(&page.busy[i])) for (volatile int k = 0; k < 300; k++) ; return NULL; }
__attribute__((noinline)) void shoot(void) { page.ammo = page.ammo - 1; }
int main(int argc, char **argv) {
    pthread_t t;
    for (int i = 0; i < (argc > 1 ? atoi(argv[1]) : 8); i++) pthread_create(&t, NULL, writer, (void *)(intptr_t)(i * 16));
    printf("%lx\n", (unsigned long)&page.ammo); fflush(stdout);
    for (int c; (c = getchar()) != EOF;) if (c == 's') { shoot(); printf("%d\n", page.ammo); fflush(stdout); }
}
