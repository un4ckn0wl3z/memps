/* The web page, carried inside the payload. */
    .section .rodata
    .globl page_start, page_end
page_start:
    .incbin PAGE_FILE
page_end:
    .byte 0
    .section .note.GNU-stack,"",%progbits
