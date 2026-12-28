/* Where the page of memps puts what a trainer is for. It has to be in the file, zeros included. */
    .section .data
    .balign 16
    .globl trainer_blob
trainer_blob:
    .ascii "MEMPS-TRAINER-DATA-1"
    .long 0
    .fill 262144, 1, 0
    .section .note.GNU-stack,"",%progbits
