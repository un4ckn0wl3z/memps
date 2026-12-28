/* pages_find against page tables made by hand. cc -Ipayload tests/pages.c payload/pages.c */
#include "pages.h"
#include <stdio.h>
static uint64_t ram[16][512]; /* page n is at physical n * 4096 */
static int rd(uint64_t p, uint64_t *e) { if (p >= sizeof ram) return -1; *e = ram[p >> 12][(p & 4095) / 8]; return 0; }
static int bad;
static void is(const char *what, int got, int want) { if (got != want) { bad++; printf("FAILED %s: %d, not %d\n", what, got, want); } }
int main(void) {
    const uint64_t P = 7, X = 1ull << 58, NX = 1ull << 63; /* present, writable, user */
    uint64_t va = 0x880ab0034ull, ph = 0, left = 0;
    int a = va >> 39 & 511, b = va >> 30 & 511, c = va >> 21 & 511, d = va >> 12 & 511;
    ram[1][a] = 2 << 12 | P; ram[2][b] = 3 << 12 | P; ram[3][c] = 4 << 12 | P; ram[4][d] = 0x123456000ull | P | NX;
    is("4 KB", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_OK);
    is("4 KB place", ph == 0x123456034ull && left == 4096 - 0x34, 1);
    is("last byte", pages_find(rd, 1 << 12, va | 0xfff, &ph, &left) == PAGES_OK && left == 1 && ph == 0x123456fffull, 1);
    is("next page", pages_find(rd, 1 << 12, va + 4096, &ph, &left), PAGES_GONE);
    ram[4][d] &= ~2ull;     is("read only", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_READONLY);
    ram[4][d] |= 2;         ram[4][d] &= ~4ull; is("the kernel's", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_PROTECTED);
    ram[4][d] |= 4 | X;     is("execute only", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_PROTECTED);
    ram[4][d] = 0x1000000000ull | P; is("beyond memory", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_ODD);
    ram[3][c] = 0x40000000ull | P | 0x80; is("2 MB", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_OK);
    is("2 MB place", ph == 0x40000000ull + (va & 0x1fffff) && left == 0x200000 - (va & 0x1fffff), 1);
    ram[3][c] |= X;         is("2 MB execute only", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_PROTECTED);
    ram[2][b] = 0x80000000ull | P | 0x80; is("1 GB", pages_find(rd, 1 << 12, va, &ph, &left) == PAGES_OK && ph == 0x80000000ull + (va & 0x3fffffff), 1);
    ram[1][a] = 0x7000000ull | P; is("table unreadable", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_ODD);
    ram[1][a] = 2 << 12 | P; ram[2][b] = 3 << 12 | P; ram[3][c] = 4 << 12 | P; ram[4][d] = 0x5000ull | 5 | X;
    is("code, as code", pages_find_fixed(rd, 1 << 12, va, &ph, &left) == PAGES_OK && ph == 0x5034, 1); is("code, as data", pages_find(rd, 1 << 12, va, &ph, &left), PAGES_READONLY);
    ram[4][d] = 0x5000ull | 1; is("the kernel's, as code", pages_find_fixed(rd, 1 << 12, va, &ph, &left), PAGES_PROTECTED);
    ram[1][a] = 0x7000000ull | P;
    is("not a user address", pages_find(rd, 1 << 12, ~0ull, &ph, &left), PAGES_ODD);
    is("no table", pages_find(rd, 0, va, &ph, &left), PAGES_ODD);
    printf("%d failed\n", bad);
    return bad != 0;
}
