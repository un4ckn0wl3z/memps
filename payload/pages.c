#include "pages.h"

#define ADDR      0x000ffffffffff000ull
#define END       0x1000000000ull /* no physical memory from here on */
#define PRESENT   (1ull << 0)
#define WRITABLE  (1ull << 1)
#define USER      (1ull << 2)
#define LARGE     (1ull << 7)
#define EXEC_ONLY (1ull << 58)    /* watched over by the hypervisor: one touch turns the console off */

static int find(pages_read_t rd, uint64_t cr3, uint64_t va, uint64_t *phys, uint64_t *left, int fixed) {
    uint64_t table = cr3 & ADDR, e = 0;
    if (!table || va >> 47) return PAGES_ODD;
    for (int shift = 39;; shift -= 9) {
        if (table >= END || rd(table + ((va >> shift) & 511) * 8, &e) != 0) return PAGES_ODD;
        if (!(e & PRESENT)) return PAGES_GONE;
        if (!(e & USER)) return PAGES_PROTECTED;
        if (!fixed && !(e & WRITABLE)) return PAGES_READONLY;
        if (shift == 12 || (shift < 39 && (e & LARGE))) {
            uint64_t size = 1ull << shift, in = va & (size - 1);
            if (!fixed && e & EXEC_ONLY) return PAGES_PROTECTED;
            *phys = (e & ADDR & ~(size - 1)) + in;
            *left = size - in;
            return *phys + *left <= END ? PAGES_OK : PAGES_ODD;
        }
        table = e & ADDR;
    }
}

int pages_find(pages_read_t rd, uint64_t cr3, uint64_t va, uint64_t *phys, uint64_t *left) { return find(rd, cr3, va, phys, left, 0); }
int pages_find_fixed(pages_read_t rd, uint64_t cr3, uint64_t va, uint64_t *phys, uint64_t *left) { return find(rd, cr3, va, phys, left, 1); }
