/* What overlay.c puts into the game's code, behind its last function. memps carries it as data and fills in
 * where the box is, twice; see box_t there for what lies in it. */
    .section .rodata
    .globl gate_code, gate_code_end, gate_fill

/* A pointer of the game to a function that it calls all the time leads here instead. It goes on to that
 * function, which finds all registers but r11 as they were; r11 belongs to nobody between functions. If memps
 * has left an errand, the thread that comes by first does it on the way. */
gate_code:
    movabsq $0x1122334455667788, %r11
    lock incl 0x14(%r11)
    cmpl    $1, 0x10(%r11)
    je      1f
    jmpq    *0x18(%r11)
1:  pushq   %rbp
    movq    %rsp, %rbp
    pushq   %rdi
    pushq   %rsi
    pushq   %rdx
    pushq   %rcx
    pushq   %r8
    pushq   %r9
    pushq   %rax
    movl    $1, %eax
    movl    $2, %ecx
    lock cmpxchgl %ecx, 0x10(%r11)
    jne     2f
    andq    $-16, %rsp
    movq    0x28(%r11), %rdi
    movq    0x30(%r11), %rsi
    movq    0x38(%r11), %rdx
    movq    0x40(%r11), %rcx
    movq    0x48(%r11), %r8
    movq    0x50(%r11), %r9
    xorl    %eax, %eax
    callq   *0x20(%r11)
    movabsq $0x1122334455667788, %r11
    movq    %rax, 0x58(%r11)
    movl    $3, 0x10(%r11)
2:  leaq    -56(%rbp), %rsp
    popq    %rax
    popq    %r9
    popq    %r8
    popq    %rcx
    popq    %rdx
    popq    %rsi
    popq    %rdi
    popq    %rbp
    jmpq    *0x18(%r11)

/* fill(a, n) with zeros. Memory that was only just asked for isn't there until something is written to it. */
    .balign 16, 0xcc
gate_fill:
    movq    %rsi, %rcx
    xorl    %eax, %eax
    rep stosb
    ret
gate_code_end:

/* The module that is put into the game, as an ELF file. */
    .globl inside_elf, inside_elf_end
    .balign 16
inside_elf:
    .incbin "inside/inside.so"
inside_elf_end:
    .byte 0
    .globl menu_font, menu_font_end
    .balign 16
menu_font:
    .incbin "font/menu.ttf"
menu_font_end:
    .byte 0
    .section .note.GNU-stack,"",%progbits
