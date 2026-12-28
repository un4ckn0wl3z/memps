/* A "game" of known content: a big area with holes in it, changed on request over stdin. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#define MB (1u << 20)
int main(int argc, char **argv) {
    size_t n = (size_t)atoi(argv[argc > 1 ? 1 : 0]) * MB;
    /* a file under it, so that the test can work out what should be found */
    FILE *f = fopen(argv[2], "r+b");
    uint8_t *m = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fileno(f), 0);
    if (m == MAP_FAILED) return 1;
    munmap(m + 5 * MB, 8192);                       /* an area of its own behind it */
    mprotect(m + 9 * MB, 4096, PROT_NONE);          /* not readable */
    mprotect(m + 11 * MB, 4096, PROT_READ);         /* not writable */
    printf("%p\n", (void *)m);
    fflush(stdout);
    getchar();
    return 0;
}
