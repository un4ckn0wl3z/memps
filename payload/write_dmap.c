/* Writing, way 1: physical memory (DMAP). */
#include "ps5.h"
#include "pages.h"

#include <string.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>

/* The way ps5debug-NG does it. The value is put where it is in physical memory, which the kernel can
 * reach at a fixed distance (the direct map). The game isn't stopped for it. A wrong place
 * there can take the console down, so for every write: only pages the game itself may write to,
 * nothing protected, and what is there must be what the system reads at the game's address. */
static uint64_t dmap; /* 0 until it is found and tried out */

static int entry_read(uint64_t phys, uint64_t *e) { return kernel_copyout(dmap + phys, e, sizeof *e); }

/* The process's top page table, and the distance to physical memory that follows from it. */
static uint64_t tables_of(int pid, uint64_t *distance) {
    uint64_t vm = 0, pm[2] = { 0, 0 };
    intptr_t proc = kernel_get_proc(pid);
    if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP || kernel_copyout(proc + KERNEL_OFFSET_PROC_P_VMSPACE, &vm, sizeof vm) != 0 || !vm) return 0;
    if (kernel_copyout(vm + KERNEL_OFFSET_VMSPACE_VM_PMAP + 0x20, pm, sizeof pm) != 0) return 0; /* address, physical address */
    if (pm[0] >> 47 != 0x1ffff || pm[0] & 0xfff || !pm[1] || pm[1] & 0xfff || pm[1] >= 0x1000000000ull) return 0;
    *distance = pm[0] - pm[1];
    return *distance & 0xffffffff || *distance >> 47 != 0x1ffff ? 0 : pm[1];
}

/* Tried on memps itself first: a number of its own has to be where the tables say. */
static int dmap_find(void) {
    static volatile uint64_t mine;
    static int state;
    if (state) return state > 0;
    state = -1;
    uint64_t d = 0, cr3 = tables_of(getpid(), &d), phys = 0, left = 0, got = 0;
    mine = 0x6d656d7073ull ^ (uint64_t)time(NULL) << 32 ^ (uint64_t)(uintptr_t)&mine;
    if (!cr3) { app_log("write: no page tables found (offset %llx)", (unsigned long long)KERNEL_OFFSET_VMSPACE_VM_PMAP); return 0; }
    dmap = d;
    int rc = pages_find(entry_read, cr3, (uint64_t)(uintptr_t)&mine, &phys, &left);
    if (rc != PAGES_OK || left < 8 || kernel_copyout(dmap + phys, &got, sizeof got) != 0 || got != mine) {
        dmap = 0;
        app_log("write: the page tables don't add up (%d)", rc);
        return 0;
    }
    state = 1;
    app_log("write: ready, without stopping the game");
    return 1;
}

/* fixed: code or constants, which the game itself can't write to. */
static size_t put(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why, int fixed) {
    size_t done = 0;
    *why = "no way found";
    if (!dmap_find()) return 0;
    uint64_t d = 0, cr3 = tables_of(pid, &d);
    *why = "the game's page tables are odd";
    if (!cr3 || d != dmap) return 0;
    while (done < len) {
        uint64_t phys = 0, left = 0;
        uint8_t is[257], there[257];
        size_t n = len - done, pre;
        int why_not, same = 0, ok;
        static const char *const words[] = { "", "nothing is there any more", "the page is read-only", "the page is protected", "the page tables are odd" };
        /* The kernel looks whether the hypervisor guards the page, and says no then. Never go on without. */
        if (fixed && mdbg(MDBG_READ, pid, addr + done, is, 1, &ok) != 1) { *why = "the console guards this code"; break; }
        if ((why_not = (fixed ? pages_find_fixed : pages_find)(entry_read, cr3, addr + done, &phys, &left)) != PAGES_OK) { *why = words[why_not]; break; }
        if (n > left) n = left;
        if (n > 256) n = 256;
        /* ps5debug-NG found that writes starting at ..FF go wrong. One byte earlier is on the same page. */
        pre = (phys & 0xff) == 0xff;
        for (int i = 0, w; i < 20 && !same; i++) /* the game may be changing it */
            same = mdbg(MDBG_READ, pid, addr + done - pre, is, n + pre, &w) == n + pre && kernel_copyout(dmap + phys - pre, there, n + pre) == 0 && !memcmp(is, there, n + pre);
        if (!same) { *why = "the place in memory could not be confirmed"; break; }
        memcpy(there + pre, buf + done, n);
        if (kernel_copyin(there, dmap + phys - pre, n + pre) != 0) { *why = "the kernel refused"; break; }
        done += n;
    }
    return done;
}
/* Much at once, into memory of our own in the game: what is there isn't compared. Less than 8 KB in one go: from
 * there on the kernel hands the pages over in another way, which this can't be used for. */
int write_dmap_parts(int pid, const part_of_t *p, int n, const char **why) {
    uint64_t d = 0, cr3, page = 1, phys = 0, left = 0;
    *why = "no way found";
    if (!dmap_find() || !(cr3 = tables_of(pid, &d)) || d != dmap) return -1;
    for (int i = 0; i < n; i++) for (uint32_t k = 0; k < p[i].len;) {
        uint64_t a = p[i].to + k, c = p[i].len - k, in = a & 0xfff;
        if (c > 0x1000 - in) c = 0x1000 - in;
        if ((a & ~0xfffull) != page) { /* found anew for each page, not for each part */
            page = a & ~0xfffull;
            if (pages_find(entry_read, cr3, page, &phys, &left) != PAGES_OK || left < 0x1000) { *why = "a page isn't there"; return -1; }
        }
        if (kernel_copyin((const uint8_t *)p[i].from + k, dmap + phys + in, c) != 0) { *why = "the kernel refused"; return -1; }
        k += (uint32_t)c;
    }
    return 0;
}
size_t write_dmap(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why) { return put(pid, addr, buf, len, why, 0); }
size_t write_dmap_fixed(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why) { return put(pid, addr, buf, len, why, 1); }
