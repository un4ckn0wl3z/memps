/* A function that notices everything a hook could spoil: flags, the 128 bytes below rsp, registers and the stack. */
#include <stdio.h>
#include <string.h>
volatile int value = 1000, calls, crooked;
int run(int x);
void helper(void), other(void);
__asm__(".text\n.intel_syntax noprefix\n"
    ".balign 16\n.globl run\nrun:\n"
    "push rbx\n mov eax, 0x5a5a5a5a\n mov ecx, 32\n"
    "1: mov dword ptr [rsp+rcx*4-0x84], eax\n dec ecx\n jnz 1b\n"
    "mov ebx, edi\n lea rdx, value[rip]\n xor r9d, r9d\n"
    "cmp edi, 5\n"                       /* the flags that have to be there after it */
    ".globl place\nplace: mov dword ptr [rdx], ebx\n nop dword ptr [rax]\n"
    "setl r9b\n cmp ebx, edi\n jne 3f\n mov ecx, 32\n"
    "2: cmp dword ptr [rsp+rcx*4-0x84], eax\n jne 3f\n dec ecx\n jnz 2b\n"
    "mov eax, r9d\n pop rbx\n ret\n"
    "3: mov eax, 99\n pop rbx\n ret\n"
    ".balign 16\n.globl other\nother: mov eax, 77\n pop rbx\n ret\n"
    ".balign 16\n.globl helper\nhelper: lea rax, [rsp+8]\n test al, 15\n jz 1f\n inc dword ptr crooked[rip]\n 1: inc dword ptr calls[rip]\n mov eax, 0x5a5a5a5a\n ret\n .balign 16, 0xcc\n.att_syntax\n");
/* Gaps for a hook, as in target.c. */
__asm__(".text\n.rept 60\n.balign 16, 0xcc\nret\n.endr\n.balign 16, 0xcc\n");
int main(void) {
    char l[32];
    printf("%p\n", (void *)&value);
    fflush(stdout);
    while (fgets(l, sizeof l, stdin)) {
        int x = 0, r;
        if (sscanf(l, "%d", &x) != 1) continue;
        r = run(x);
        printf("%d %d %d %d\n", r, value, calls, crooked);
        fflush(stdout);
    }
    return 0;
}
