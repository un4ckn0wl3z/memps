/* Stands in for the console on Linux, for the tests. */
#define _GNU_SOURCE
#include "app.h"

#include <ctype.h>
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <sys/vfs.h>
#include <unistd.h>

const char *const SYS_DATA_DIR = TRAINER ? "/tmp/memps-trainer-host" : "/tmp/memps-host";
const size_t      SYS_PAGE = 0x1000;

void sys_boot(void) { app_log("boot: host build"); }
void sys_notify(const char *t) { app_log("notify: %s", t); }
int  sys_lan_ip(char *o, size_t n) { snprintf(o, n, "127.0.0.1"); return 0; }
long long sys_free_bytes(const char *path) {
    struct statfs st;
    return statfs(path, &st) == 0 ? (long long)st.f_bavail * (long long)st.f_bsize : -1;
}

static size_t slurp(int pid, const char *what, char *b, size_t cap) {
    char p[64];
    snprintf(p, sizeof p, "/proc/%d/%s", pid, what);
    FILE *f = fopen(p, "r");
    size_t n = f ? fread(b, 1, cap - 1, f) : 0;
    b[n] = 0;
    if (f) fclose(f);
    return n;
}

proc_t *sys_procs(int *count) {
    DIR *d = opendir("/proc");
    if (!d) return NULL;
    proc_t *out = calloc(4096, sizeof *out);
    int n = 0;
    static char env[256 * 1024];
    for (struct dirent *e; out && n < 4096 && (e = readdir(d));) {
        if (!isdigit((unsigned char)*e->d_name) || atoi(e->d_name) == getpid()) continue;
        proc_t *p = &out[n];
        p->pid = atoi(e->d_name);
        if (!slurp(p->pid, "comm", p->name, sizeof p->name)) continue;
        p->name[strcspn(p->name, "\n")] = 0;
        size_t k = slurp(p->pid, "environ", env, sizeof env);
        for (size_t i = 0; i < k; i += strlen(env + i) + 1) if (!strncmp(env + i, "TITLE_ID=", 9)) snprintf(p->title_id, sizeof p->title_id, "%.9s", env + i + 9);
        long pages = 0;
        if (slurp(p->pid, "statm", env, sizeof env)) sscanf(env, "%*d %ld", &pages);
        p->resident = (uint64_t)pages * SYS_PAGE;
        p->system = !*p->title_id && !strstr(p->name, "target");
        n++;
    }
    closedir(d);
    *count = n;
    return out;
}

int sys_alive(int pid) {
    char b[512], *p;
    return slurp(pid, "stat", b, sizeof b) && (p = strrchr(b, ')')) && p[2] != 'Z';
}

map_t *sys_maps(int pid, int *count) {
    char p[64], l[4400];
    snprintf(p, sizeof p, "/proc/%d/maps", pid);
    FILE *f = fopen(p, "r");
    if (!f) return NULL;
    map_t *out = calloc(65536, sizeof *out);
    int n = 0;
    while (out && n < 65536 && fgets(l, sizeof l, f)) {
        unsigned long a, b;
        char r[5];
        if (sscanf(l, "%lx-%lx %4s", &a, &b, r) != 3 || strstr(l, "[v")) continue;
        out[n++] = (map_t){ a, b, (r[0] == 'r' ? MAP_R : 0) | (r[1] == 'w' ? MAP_W : 0) | (r[2] == 'x' ? MAP_X : 0) };
    }
    fclose(f);
    *count = n;
    return out;
}

/* The program and its .so files stand for eboot.bin and .prx. */
mod_t *sys_mods(int pid, int *count) {
    char p[64], exe[512], l[4400];
    mod_t *out = calloc(256, sizeof *out);
    int n = 0;
    *count = 0;
    if (!out) return NULL;
    snprintf(p, sizeof p, "/proc/%d/exe", pid);
    ssize_t k = readlink(p, exe, sizeof exe - 1);
    exe[k > 0 ? k : 0] = 0;
    uint64_t a0, s0;
    if (getenv("MARKED") && mem_marked(pid, &a0, &s0) == 0) { out[0] = (mod_t){ "eboot.bin", a0, s0, 0 }; *count = 1; return out; }
    snprintf(p, sizeof p, "/proc/%d/maps", pid);
    FILE *f = fopen(p, "r");
    while (f && fgets(l, sizeof l, f)) {
        unsigned long a, b;
        l[strcspn(l, "\n")] = 0;
        if (sscanf(l, "%lx-%lx", &a, &b) != 2 || strchr(l, '[')) continue;
        char *path = strchr(l, '/'), *name = path ? strrchr(path, '/') + 1 : NULL;
        if (name && !strcmp(path, exe)) name = "eboot.bin";
        else if (name && !strstr(name, ".so")) continue;
        if (n && a == out[n - 1].base + out[n - 1].size && (!name || !strncmp(out[n - 1].name, name, 39))) out[n - 1].size = b - out[n - 1].base; /* .bss has no name */
        else if (name && n < 256) { out[n] = (mod_t){ .base = a, .size = b - a, .system = !strncmp(path, "/usr/", 5) || !strncmp(path, "/lib", 4) }; snprintf(out[n++].name, 40, "%s", name); }
    }
    if (f) fclose(f);
    if (getenv("ODD_END")) for (int i = 0; i < n; i++) if (!strcmp(out[i].name, "eboot.bin")) out[i].size += 0x5db0; /* as in a file that has more than is loaded */
    *count = n;
    return out;
}
void sys_version(const char *title_id, char out[17]) { /* 01.00, unless a test says otherwise */
    snprintf(out, 17, "%s", *title_id ? "01.00" : "");
    FILE *f = fopen("/tmp/memps-host/version", "r");
    if (f) { if (fscanf(f, "%16s", out) != 1) *out = 0; fclose(f); }
}

size_t sys_read(int pid, uint64_t addr, void *buf, size_t len) {
    size_t done = 0;
    while (done < len) { /* page by page at the end of what is there, as the console does */
        struct iovec l = { (char *)buf + done, len - done }, r = { (void *)(addr + done), len - done };
        ssize_t n = process_vm_readv(pid, &l, 1, &r, 1, 0);
        if (n <= 0) break;
        done += (size_t)n;
    }
    return done;
}
/* One way does it all here, but mdbg refuses, as on firmware 14. */
static _Atomic int way;
int  sys_write_auto(void) { return W_DMAP; }
void sys_write_way(int w) { way = w; }
void sys_write_together(int on) { (void)on; }
void sys_write_end(void) {}
size_t sys_write(int pid, uint64_t addr, const void *buf, size_t len) {
    if (way == W_MDBG) return 0;
    struct iovec l = { (void *)(uintptr_t)buf, len }, r = { (void *)addr, len };
    ssize_t n = process_vm_writev(pid, &l, 1, &r, 1, 0);
    return n < 0 ? 0 : (size_t)n;
}
int sys_write_parts(int pid, const part_of_t *p, int n) { int w = way, rc = 0; way = 0; for (int i = 0; i < n; i++) if (sys_write(pid, p[i].to, p[i].from, p[i].len) != p[i].len) rc = -1; way = w; return rc; }
/* Are all threads of it stopped? */
static int stopped(int pid) {
    char p[300], l[600];
    snprintf(p, sizeof p, "/proc/%d/task", pid);
    DIR *d = opendir(p);
    int all = d != NULL;
    for (struct dirent *e; d && all && (e = readdir(d));) {
        if (*e->d_name == '.') continue;
        snprintf(p, sizeof p, "/proc/%d/task/%s/stat", pid, e->d_name);
        FILE *f = fopen(p, "r");
        const char *s = f && fgets(l, sizeof l, f) ? strrchr(l, ')') : NULL;
        if (s && s[1] && !strchr("TtZX", s[2])) all = 0;
        if (f) fclose(f);
    }
    if (d) closedir(d);
    return all;
}
/* Linux copies even eight bytes with rep movsb, and a thread that runs through them just then can see half of them:
 * about once in 20,000 times, measured without memps. One plain store of eight bytes never did it, but another
 * process can't be reached with one. So the process is stopped meanwhile, wherever its threads are. Only here. */
static size_t put_fixed(int pid, uint64_t addr, const void *buf, size_t len);
size_t sys_write_fixed(int pid, uint64_t addr, const void *buf, size_t len) {
    int was = stopped(pid);
    if (!was && kill(pid, SIGSTOP) == 0) for (int i = 0; i < 2000 && !stopped(pid); i++) usleep(50);
    size_t n = put_fixed(pid, addr, buf, len);
    if (!was) kill(pid, SIGCONT);
    return n;
}
static size_t put_fixed(int pid, uint64_t addr, const void *buf, size_t len) {
    char p[64];
    snprintf(p, sizeof p, "/proc/%d/mem", pid);
    FILE *f = way == W_MDBG ? NULL : fopen(p, "r+b");
    size_t n = f && fseeko(f, (off_t)addr, SEEK_SET) == 0 ? fwrite(buf, 1, len, f) : 0;
    if (f && fclose(f) != 0) n = 0;
    return n;
}
int sys_pause(int pid, int on) { return kill(pid, on ? SIGSTOP : SIGCONT); }

/* ---------- code of our own in the game ---------- */

const int SYS_MAP_ANON = 0x20;

int sys_symbols(int pid, const char *name, uint64_t *out, int max) { return max > 0 && (*out = sys_symbol(pid, name)); }
/* From the program itself and its libraries. */
uint64_t sys_symbol(int pid, const char *name) {
    char p[64], l[4400], last[4400] = "";
    uint64_t at = 0;
    snprintf(p, sizeof p, "/proc/%d/maps", pid);
    FILE *m = fopen(p, "r");
    while (m && !at && fgets(l, sizeof l, m)) {
        unsigned long base;
        l[strcspn(l, "\n")] = 0;
        char *path = strchr(l, '/');
        if (!path || !strcmp(path, last) || sscanf(l, "%lx", &base) != 1) continue;
        snprintf(last, sizeof last, "%s", path);
        FILE *f = fopen(path, "rb");
        Elf64_Ehdr e;
        if (f && fread(&e, sizeof e, 1, f) == 1 && !memcmp(e.e_ident, ELFMAG, 4)) {
            for (int i = 0; i < e.e_shnum && !at; i++) {
                Elf64_Shdr s, t;
                if (fseek(f, (long)e.e_shoff + i * (long)sizeof s, SEEK_SET) || fread(&s, sizeof s, 1, f) != 1 || s.sh_type != SHT_DYNSYM) continue;
                if (fseek(f, (long)e.e_shoff + s.sh_link * (long)sizeof t, SEEK_SET) || fread(&t, sizeof t, 1, f) != 1) continue;
                Elf64_Sym *y = malloc(s.sh_size);
                char *names = malloc(t.sh_size + 1);
                if (y && names && !fseek(f, (long)s.sh_offset, SEEK_SET) && fread(y, 1, s.sh_size, f) == s.sh_size && !fseek(f, (long)t.sh_offset, SEEK_SET) && fread(names, 1, t.sh_size, f) == t.sh_size) {
                    names[t.sh_size] = 0;
                    for (size_t k = 0; k < s.sh_size / sizeof *y && !at; k++) if (y[k].st_value && ELF64_ST_TYPE(y[k].st_info) == STT_FUNC && y[k].st_name < t.sh_size && !strcmp(names + y[k].st_name, name)) at = (e.e_type == ET_DYN ? base : 0) + y[k].st_value;
                }
                free(y);
                free(names);
            }
        }
        if (f) fclose(f);
    }
    if (m) fclose(m);
    return at;
}
int sys_runnable(int pid, uint64_t a, size_t len) { (void)pid; (void)a; (void)len; return 1; }
