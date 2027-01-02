/* Behind the last of a program's code: constants, and then whole pages of nothing. */
    .section .fini, "ax", @progbits
    .ascii "constants"
    .fill 12288, 1, 0
    .section .note.GNU-stack, "", %progbits
