/* A function that four threads call all the time, and that notices when a register or a flag isn't as it was. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
static volatile int go = 1;
static uint64_t good[4], bad[4];
static int table[700]; /* some variables without a content */
__asm__(".text\n.balign 16\n.rept 600\nret\n.fill 15, 1, 0xcc\n.endr\n"
        /* The first instruction is long enough for a jump, so that it is replaced in one go: with shorter ones a thread
         * may stand between them just then, and here it would. Uses rcx, r11, r15, xmm0 and the carry flag that the caller set. */
        ".globl mix\n.balign 16\nmix: lea 0x12345678(%rdi), %r10\npush %rbp\nmov %rsp, %rbp\npush %r15\nadc $0, %rdi\nlea (%rdi,%rsi,2), %rax\nadd %rdx, %rax\nadd %rcx, %rax\nadd %r11, %rax\nmovq %xmm0, %r15\nadd %r15, %rax\npop %r15\npop %rbp\nret\n.fill 32, 1, 0xcc\n");
static void *run(void *x) {
    int k = (int)(long)x;
    for (uint64_t i = 1; go; i++) {
        uint64_t r, a = i & 15, b = i * 3, c = i * 5, d = i * 7, e = i * 11, f = i ^ 0x1234567;
        __asm__ volatile("movq %6, %%xmm0\nmov %5, %%r11\nmov %4, %%rcx\nmov %3, %%rdx\nmov %2, %%rsi\nmov %1, %%rdi\nstc\ncall mix\nmov %%rax, %0" : "=&r"(r) : "r"(a), "r"(b), "r"(c), "r"(d), "r"(e), "r"(f) : "rax", "rdi", "rsi", "rdx", "rcx", "r10", "r11", "xmm0", "cc", "memory");
        if (r == a + 1 + b * 2 + c + d + e + f) good[k]++; else bad[k]++;
        table[(i * 31) % 700]++;
    }
    return NULL;
}
int main(void) {
    pthread_t t[4];
    uint64_t g = 0, b = 0;
    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, run, (void *)i);
    getchar();
    go = 0;
    for (int i = 0; i < 4; i++) { pthread_join(t[i], NULL); g += good[i]; b += bad[i]; }
    printf("%s %lu %lu\n", b ? "bad" : "good", (unsigned long)g, (unsigned long)b);
    return 0;
}
