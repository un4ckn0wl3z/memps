/* The web pages, carried inside the payload. */
    .section .rodata
    .globl page_start, page_end, trainer_page, trainer_page_end, trainer_elf, trainer_elf_end
page_start:
#if !TRAINER
    .incbin "build-page/page.html"
#endif
page_end:
    .byte 0
trainer_page:
    .incbin "trainer.html"
trainer_page_end:
    .byte 0
/* The trainer without its contents, as gzip: the browser unpacks it, fills it in, and saves it. */
trainer_elf:
#if !TRAINER
    .incbin TRAINER_FILE
#endif
trainer_elf_end:
    .byte 0
    .section .note.GNU-stack,"",%progbits
