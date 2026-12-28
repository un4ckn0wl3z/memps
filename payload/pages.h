/* From an address in a process to the place in physical memory, through its page tables. */
#pragma once
#include <stdint.h>
#include <stddef.h>

/* Reads one 8-byte entry at a physical address. 0 is fine. */
typedef int (*pages_read_t)(uint64_t phys, uint64_t *entry);

enum { PAGES_OK, PAGES_GONE, PAGES_READONLY, PAGES_PROTECTED, PAGES_ODD };

/* *left is how many bytes follow without a gap, up to the end of the page. Anything but plain data
 * that the process itself may write to is turned down. */
int pages_find(pages_read_t rd, uint64_t cr3, uint64_t va, uint64_t *phys, uint64_t *left);
