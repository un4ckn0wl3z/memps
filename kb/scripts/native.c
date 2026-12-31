/* บทที่ 10: รันฟังก์ชันจากไฟล์ ELF ตรงๆ บน CPU จริง ไม่จำลอง (Linux หรือ WSL)
 *
 *   gcc -O1 -o native native.c && ./native ../lab/minigame.elf
 *
 * วางส่วนต่างๆ ของไฟล์ลงที่อยู่เดิมของมันในโปรแกรมของเรา แล้วเรียกฟังก์ชันผ่านพอยน์เตอร์
 * CPU จริงรู้จัก AVX ครบ จึงเชื่อผลได้ แต่ไม่มีอะไรกั้น: ฟังก์ชันที่เรียกทำได้ทุกอย่างที่โปรแกรมเราทำได้
 * ใช้กับไฟล์ที่ไว้ใจ และกับฟังก์ชันที่อ่านแล้วว่าไม่เรียกระบบ
 *
 * โค้ดของ PS5 ใช้ calling convention เดียวกับ Linux (rdi, rsi, rdx, rcx, r8, r9 และ xmm0) จึงเรียกกันได้เลย */
#define _GNU_SOURCE
#include <elf.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static uint64_t base = UINT64_MAX;
static void load(const char *file) {
    int fd = open(file, O_RDONLY);
    Elf64_Ehdr h;
    if (fd < 0 || pread(fd, &h, sizeof h, 0) != sizeof h) { perror(file); exit(1); }
    for (int i = 0; i < h.e_phnum; i++) {
        Elf64_Phdr p;
        if (pread(fd, &p, sizeof p, (off_t)(h.e_phoff + (uint64_t)i * h.e_phentsize)) != sizeof p) exit(1);
        if (p.p_type != PT_LOAD) continue;
        uint64_t lo = p.p_vaddr & ~0xfffull, hi = (p.p_vaddr + p.p_memsz + 0xfff) & ~0xfffull;
        if (mmap((void *)lo, hi - lo, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != (void *)lo) { perror("ที่อยู่นี้ไม่ว่าง"); exit(1); }
        if (pread(fd, (void *)p.p_vaddr, p.p_filesz, (off_t)p.p_offset) != (ssize_t)p.p_filesz) exit(1);
        if (p.p_flags & PF_X) mprotect((void *)lo, hi - lo, PROT_READ | PROT_EXEC);
        if (lo < base) base = lo;
    }
    close(fd);
}
#define AT(offset, type) ((type)(base + (offset)))

int main(int argc, char **argv) {
    load(argc > 1 ? argv[1] : "../lab/minigame.elf");
    /* stamina ปลอมหนึ่งชิ้น: เจ้าของที่ +8, กล่องที่ +18 (จำนวนขีด +4, รายการขีด +8, เต็ม +48, ตอนนี้ +50) */
    static uint8_t stamina[0x100], bar[0x44], owner[0x100];
    void (*change)(void *, float, int) = AT(0x13E0, void (*)(void *, float, int));
    *(void **)(stamina + 8) = owner;
    *(uint32_t *)(stamina + 0x18 + 4) = 1;
    *(void **)(stamina + 0x18 + 8) = bar;
    /* ขีดเต็ม 50: กุญแจเป็น 0 ทำให้สูตรเหลือแค่กลับบิตแล้วหมุน 3 (ดูบทที่ 7) */
    float full = 50; uint32_t u; memcpy(&u, &full, 4); u = ~u; u = u << 3 | u >> 29;
    memcpy(bar + 4, &u, 4); memcpy(bar + 0xc, &u, 4);
    for (int i = 0; i < 3; i++) { change(stamina, -2.75f, 0); printf("ลด 2.75: เหลือ %g จาก %g\n", *(float *)(stamina + 0x68), *(float *)(stamina + 0x60)); }
    change(stamina, 100, 0);
    printf("เพิ่ม 100: เป็น %g (ไม่เกินเต็ม)\n", *(float *)(stamina + 0x68));
}
