/* Everything that is only true on the console. */
#include "ps5.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>

const char *const SYS_DATA_DIR = TRAINER ? "/data/memps-trainer" : "/data/memps"; /* both can run at once */
const size_t      SYS_PAGE = 0x4000;

typedef struct {
    char reserved[45];
    char message[3075];
} notify_t;

typedef struct { unsigned long type, op; } mdbg_cmd_t;
typedef struct { int pid; unsigned long addr, buf, len; } mdbg_args_t;
typedef struct { int status; unsigned long len; } mdbg_res_t;

int sceKernelSendNotificationRequest(int, notify_t *, size_t, int);
int sceKernelGetAppInfo(pid_t, void *);
int sceNetCtlInit(void);
int sceNetCtlGetInfo(int, void *);
int mdbg_call(mdbg_cmd_t *, mdbg_args_t *, mdbg_res_t *);

/* Only this process: root, the real file system, a system identity. */
void sys_boot(void) {
    pid_t pid = getpid();
    int uid = getuid(), rc = 0;
    if (uid != 0) {
        rc |= kernel_set_ucred_uid(pid, 0);
        rc |= kernel_set_ucred_ruid(pid, 0);
        rc |= kernel_set_ucred_svuid(pid, 0);
    }
    if (access("/user/app", F_OK) != 0) {
        intptr_t root = kernel_get_root_vnode();
        if (root) {
            rc |= kernel_set_proc_rootdir(pid, root);
            rc |= kernel_set_proc_jaildir(pid, 0);
        }
    }
    rc |= kernel_set_ucred_authid(pid, AUTHID_SYSTEM);
    uint8_t caps[16];
    memset(caps, 0xff, sizeof caps);
    rc |= kernel_set_ucred_caps(pid, caps);
    app_log("boot: fw=%08x uid=%d files=%s rc=%d", kernel_get_fw_version(), uid, access("/user/app", F_OK) == 0 ? "ok" : "NO", rc);
}

void sys_notify(const char *text) {
    static notify_t r;
    memset(&r, 0, sizeof r);
    snprintf(r.message, sizeof r.message, "%s", text);
    sceKernelSendNotificationRequest(0, &r, sizeof r, 0);
}

int sys_lan_ip(char *out, size_t cap) {
    char info[512];
    memset(info, 0, sizeof info);
    sceNetCtlInit(); /* an error means it is up already */
    if (sceNetCtlGetInfo(14 /* IP address */, info) != 0 || !info[0]) return -1;
    info[sizeof info - 1] = 0;
    snprintf(out, cap, "%s", info);
    return 0;
}

long long sys_free_bytes(const char *path) {
    struct statfs st;
    return statfs(path, &st) == 0 ? (long long)st.f_bavail * (long long)st.f_bsize : -1;
}

/* The system hands these lists out one at a time. */
static pthread_mutex_t list_lock = PTHREAD_MUTEX_INITIALIZER;

static uint8_t *query(int what, int arg, size_t *len) {
    int mib[4] = { CTL_KERN, KERN_PROC, what, arg };
    uint8_t *b = NULL;
    pthread_mutex_lock(&list_lock);
    for (int i = 0; i < 4; i++) {
        size_t n = 0;
        if (sysctl(mib, 4, NULL, &n, NULL, 0) != 0 || !n || n > 64u << 20) break;
        n += n / 4 + 4096; /* it may grow until the second call */
        if (!(b = calloc(1, n))) break;
        if (sysctl(mib, 4, b, &n, NULL, 0) == 0) { *len = n; break; }
        free(b);
        b = NULL;
        if (errno != ENOMEM) break;
    }
    pthread_mutex_unlock(&list_lock);
    return b;
}

pthread_mutex_t identity = PTHREAD_MUTEX_INITIALIZER;

/* Four capitals and five digits, as in PPSA01234. NPXS are the console's own programs. */
static int find_title(const uint8_t *b, size_t len, char out[12]) {
    for (size_t i = 0; i + 9 <= len; i++) {
        int k = 0;
        while (k < 4 && b[i + k] >= 'A' && b[i + k] <= 'Z') k++;
        while (k >= 4 && k < 9 && b[i + k] >= '0' && b[i + k] <= '9') k++;
        if (k < 9 || !memcmp(b + i, "NPXS", 4)) continue;
        memcpy(out, b + i, 9);
        out[9] = 0;
        return 1;
    }
    return 0;
}

/* Where the title stands in the answer is not the same on every firmware, so it is looked for. */
static void title_of(int pid, const char *name, char out[12]) {
    uint8_t b[0x200];
    *out = 0;
    memset(b, 0, sizeof b);
    if (sceKernelGetAppInfo(pid, b) == 0 && find_title(b, sizeof b, out)) return;
    if (strcmp(name, "eboot.bin")) return;
    pthread_mutex_lock(&identity);
    intptr_t proc = kernel_get_proc(pid); /* the kernel's own note about it */
    if (proc && kernel_copyout(proc + 0x440, b, sizeof b) == 0) find_title(b, sizeof b, out);
    pthread_mutex_unlock(&identity);
}

proc_t *sys_procs(int *count) {
    size_t len = 0;
    uint8_t *b = query(KERN_PROC_PROC, 0, &len);
    if (!b) return NULL;
    proc_t *out = NULL;
    int n = 0;
    for (size_t at = 0; at + sizeof(struct kinfo_proc) <= len;) {
        const struct kinfo_proc *k = (const void *)(b + at);
        if (k->ki_structsize < (int)sizeof *k) break;
        at += (size_t)k->ki_structsize;
        if (k->ki_pid <= 0 || k->ki_pid == getpid() || k->ki_stat == SZOMB) continue;
        proc_t *o = realloc(out, (size_t)(n + 1) * sizeof *o);
        if (!o) break;
        out = o;
        proc_t *p = &out[n++];
        memset(p, 0, sizeof *p);
        p->pid = k->ki_pid;
        snprintf(p->name, sizeof p->name, "%s", k->ki_comm);
        p->resident = (uint64_t)k->ki_rssize * PAGE_SIZE;
        title_of(p->pid, p->name, p->title_id);
        /* The rest, but for payloads, is the console's own. */
        p->system = !*p->title_id && strcmp(p->name, "eboot.bin") && !strstr(p->name, ".elf") && !strstr(p->name, "payload") && !strstr(p->name, "homebrew") && !strstr(p->name, "memps");
    }
    free(b);
    *count = n;
    return out ? out : calloc(1, sizeof *out);
}

int sys_alive(int pid) { return kill(pid, 0) == 0 || errno == EPERM; }

map_t *sys_maps(int pid, int *count) {
    size_t len = 0;
    uint8_t *b = query(KERN_PROC_VMMAP, pid, &len);
    if (!b) return NULL;
    map_t *out = NULL;
    int n = 0, cap = 0;
    for (size_t at = 0; at + offsetof(struct kinfo_vmentry, kve_path) <= len;) {
        const struct kinfo_vmentry *k = (const void *)(b + at);
        if (k->kve_structsize < (int)offsetof(struct kinfo_vmentry, kve_path)) break; /* the empty end */
        at += (size_t)k->kve_structsize;
        if (k->kve_end <= k->kve_start) continue;
        if (n == cap) {
            map_t *o = realloc(out, (size_t)(cap = cap ? cap * 2 : 256) * sizeof *o);
            if (!o) break;
            out = o;
        }
        out[n++] = (map_t){ k->kve_start, k->kve_end, (k->kve_protection & KVME_PROT_READ ? MAP_R : 0) | (k->kve_protection & KVME_PROT_WRITE ? MAP_W : 0) | (k->kve_protection & KVME_PROT_EXEC ? MAP_X : 0) };
    }
    free(b);
    *count = n;
    return out ? out : calloc(1, sizeof *out);
}

/* What the system loaded for a process, from its own list; the first fields of the SDK's
 * dynlib_obj_t. Handle 0 is the game itself. */
typedef struct { uint64_t next, path, x[2], refs, handle, mapbase, mapsize; } dynlib_t;

/* Everything but a payload brings its own modules. */
static int is_payload(int pid) {
    int n = 0, yes = 0;
    proc_t *p = sys_procs(&n);
    for (int i = 0; i < n; i++) if (p[i].pid == pid) yes = !p[i].system && !*p[i].title_id && strcmp(p[i].name, "eboot.bin");
    free(p);
    return yes;
}

mod_t *sys_mods(int pid, int *count) {
    int cap = 512, n = 0;
    mod_t *out = calloc((size_t)cap, sizeof *out);
    *count = 0;
    if (!out) return NULL;
    if (is_payload(pid)) { /* it lives inside another program, whose modules aren't its own */
        if (mem_marked(pid, &out[0].base, &out[0].size) == 0) { strcpy(out[0].name, "eboot.bin"); *count = 1; }
        return out;
    }
    pthread_mutex_lock(&identity);
    intptr_t proc = kernel_get_proc(pid), at = 0;
    if (proc) kernel_copyout(proc + 0x3e8, &at, sizeof at);
    if (at) kernel_copyout(at, &at, sizeof at);
    for (int i = 0; at && i < 1024 && n < cap; i++) {
        dynlib_t o;
        char path[256] = "";
        if (kernel_copyout(at, &o, sizeof o) != 0) break;
        if (o.path) kernel_copyout((intptr_t)o.path, path, sizeof path - 1);
        const char *name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
        if (o.mapbase && o.mapsize && o.mapsize <= 4ull << 30 && (o.handle == 0 || *name)) {
            mod_t *m = &out[n++];
            m->base = o.mapbase;
            m->size = o.mapsize;
            snprintf(m->name, sizeof m->name, "%s", o.handle == 0 ? "eboot.bin" : name);
            m->system = o.handle != 0 && (strstr(path, "/common/lib") || strstr(path, "/priv/lib") || strstr(name, ".sprx"));
        }
        at = (intptr_t)o.next;
    }
    pthread_mutex_unlock(&identity);
    static int told;
    if (told != pid) {
        told = pid;
        app_log("modules: %d", n);
        for (int i = 0; i < n; i++) if (!out[i].system) app_log("module: %s %llx, %llu KB", out[i].name, (unsigned long long)out[i].base, (unsigned long long)out[i].size >> 10);
    }
    *count = n;
    return out;
}

static char *small_file(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    char *b = f ? calloc(1, 256 * 1024 + 1) : NULL;
    if (b) *n = fread(b, 1, 256 * 1024, f);
    if (f) fclose(f);
    return b;
}
static void take_version(const char *s, size_t n, char out[17]) {
    size_t k = 0;
    while (k < n && k < 16 && (strchr("0123456789.", s[k]) && s[k])) { out[k] = s[k]; k++; }
    out[k] = 0;
}
static uint32_t le(const char *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | (uint8_t)p[n]; return v; }

void sys_version(const char *id, char out[17]) {
    static const char *const dirs[] = { "/system_data/priv/appmeta", "/system_data/priv/appmeta/external", "/user/appmeta", "/user/appmeta/external" };
    *out = 0;
    for (size_t i = 0; *id && i < sizeof dirs / sizeof *dirs && !*out; i++) {
        char p[128], *b, *s;
        size_t n = 0;
        snprintf(p, sizeof p, "%s/%s/param.json", dirs[i], id);
        if ((b = small_file(p, &n)) && (s = strstr(b, "\"contentVersion\"")) && (s = strchr(s, ':')) && (s = strchr(s, '"'))) take_version(s + 1, strlen(s + 1), out);
        free(b);
        if (*out) break;
        snprintf(p, sizeof p, "%s/%s/param.sfo", dirs[i], id);
        if ((b = small_file(p, &n)) && n > 20 && !memcmp(b, "\0PSF", 4)) {
            uint32_t keys = le(b + 8, 4), data = le(b + 12, 4), c = le(b + 16, 4);
            for (uint32_t k = 0; k < c && 20 + (size_t)k * 16 + 16 <= n; k++) {
                const char *e = b + 20 + k * 16;
                size_t name = (size_t)keys + le(e, 2), len = le(e + 4, 4), at = (size_t)data + le(e + 12, 4);
                if (name + 8 <= n && at <= n && len <= n - at && !memcmp(b + name, "APP_VER", 8)) take_version(b + at, len, out);
            }
        }
        free(b);
    }
}

/* The system's own way to look into a process. It checks each page and answers with an error
 * where nothing may be read. Going to physical memory instead would be faster, but touching
 * the protected code of firmware 14 that way turns the console off.
 *
 * The SDK has mdbg_copyout for this, but that says "fine" when only a part was read. */
size_t mdbg(unsigned long op, int pid, uint64_t addr, void *buf, size_t len, int *error) {
    size_t done = 0;
    *error = 0;
    if (kernel_set_ucred_authid(getpid(), AUTHID_COREDUMP) != 0) return 0;
    while (done < len) {
        mdbg_cmd_t c = { 1, op };
        mdbg_args_t a = { pid, addr + done, (unsigned long)buf + done, len - done };
        mdbg_res_t r = { 0, 0 };
        errno = 0;
        int rc = mdbg_call(&c, &a, &r);
        if (rc != 0 || !r.len || r.len > len - done) { *error = !rc ? r.status : errno ? errno : rc; break; }
        done += r.len;
    }
    kernel_set_ucred_authid(getpid(), AUTHID_SYSTEM);
    return done;
}

size_t sys_read(int pid, uint64_t addr, void *buf, size_t len) {
    int e;
    pthread_mutex_lock(&identity);
    size_t n = mdbg(MDBG_READ, pid, addr, buf, len, &e);
    pthread_mutex_unlock(&identity);
    return n;
}

/* ---------- writing: three ways, chosen in the settings ---------- */

size_t write_mdbg(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why) {
    int e;
    size_t n = mdbg(MDBG_WRITE, pid, addr, (void *)(uintptr_t)buf, len, &e);
    *why = e == EPERM ? "the system refused (not permitted; from firmware 8.40 on it always does)" : "the system refused";
    return n;
}

static int way = W_AUTO, together;
static const char *told; /* the last thing that went wrong, or this when all is well: */
static const char FINE[] = "";

/* What "automatic" stands for on this firmware. */
int sys_write_auto(void) { return (kernel_get_fw_version() & 0xffff0000u) < 0x08400000u ? W_MDBG : W_DMAP; }

void sys_write_way(int w) {
    pthread_mutex_lock(&identity);
    ptrace_let_go();
    way = w;
    told = NULL;
    pthread_mutex_unlock(&identity);
}

size_t sys_write(int pid, uint64_t addr, const void *buf, size_t len) {
    const char *why = "";
    struct timespec a, b;
    pthread_mutex_lock(&identity);
    int w = way == W_AUTO ? sys_write_auto() : way;
    clock_gettime(CLOCK_MONOTONIC, &a);
    size_t n = (w == W_MDBG ? write_mdbg : w == W_PTRACE ? write_ptrace : write_dmap)(pid, addr, buf, len, &why);
    if (!together) ptrace_let_go();
    clock_gettime(CLOCK_MONOTONIC, &b);
    if (n != len && told != why) app_log("write: %s, %llx: %s", WRITE_WAYS[w].id, (unsigned long long)addr, why);
    if (n == len && told != FINE) app_log("write: %s works, took %ld us", WRITE_WAYS[w].id, (long)((b.tv_sec - a.tv_sec) * 1000000 + (b.tv_nsec - a.tv_nsec) / 1000));
    told = n == len ? FINE : why;
    pthread_mutex_unlock(&identity);
    return n;
}

/* By DMAP, whatever is chosen: it is only for memory of our own, and the others would take far too long. */
int sys_write_parts(int pid, const part_of_t *p, int n) {
    const char *why = "";
    pthread_mutex_lock(&identity);
    int rc = write_dmap_parts(pid, p, n, &why);
    pthread_mutex_unlock(&identity);
    if (rc) app_log("write: %d parts, from %llx on: %s", n, (unsigned long long)(n ? p[0].to : 0), why);
    return rc;
}

void sys_write_together(int on) {
    pthread_mutex_lock(&identity);
    together = on;
    if (!on) ptrace_let_go();
    pthread_mutex_unlock(&identity);
}

/* The lock is kept: a game that is attached when memps ends would end with it. */
void sys_write_end(void) {
    pthread_mutex_lock(&identity);
    ptrace_let_go();
}

/* Code, or a table of constants. Reading it back is up to the caller. */
size_t sys_write_fixed(int pid, uint64_t addr, const void *buf, size_t len) {
    const char *why = "";
    pthread_mutex_lock(&identity);
    int w = way == W_AUTO ? sys_write_auto() : way;
    size_t n = (w == W_MDBG ? write_mdbg : w == W_PTRACE ? write_ptrace : write_dmap_fixed)(pid, addr, buf, len, &why);
    if (!together) ptrace_let_go();
    if (n != len) app_log("write: code, %s, %llx: %s", WRITE_WAYS[w].id, (unsigned long long)addr, why);
    pthread_mutex_unlock(&identity);
    return n;
}

int sceKernelLoadStartModule(const char *, size_t, const void *, uint32_t, void *, int *);
int sceKernelDlsym(int, const char *, void *);

/* ps5debug-NG calls this after each stop. It runs inside SceShellCore, though, and firmware 13.42 is said to
 * refuse this call to every other program. Up to now it was never even found from here (14.42), so nothing
 * relies on it. What a stop as a debugger leaves behind, paused reading from the disk, stays that way. */
void app_continue(int pid) {
    static int (*app_of)(int, int *), (*go_on)(int), tried;
    if (!tried) {
        tried = 1;
        int h = sceKernelLoadStartModule("/system/common/lib/libSceSysCore.sprx", 0, NULL, 0, NULL, NULL);
        if (h < 0 || sceKernelDlsym(h, "_sceApplicationGetAppId", &app_of) != 0 || sceKernelDlsym(h, "sceApplicationContinue", &go_on) != 0) { app_of = NULL; go_on = NULL; }
        app_log(go_on ? "app: sceApplicationContinue was found" : "app: sceApplicationContinue isn't there for memps, as expected; a game may not load from the disk any more after a stop as a debugger");
    }
    int id = 0;
    if (app_of && go_on && app_of(pid, &id) == 0) go_on(id);
}

int sys_pause(int pid, int on) {
    pthread_mutex_lock(&identity);
    int rc = kill(pid, on ? SIGSTOP : SIGCONT);
    if (!on) app_continue(pid);
    if (rc == 0) paused_pid = on ? pid : 0;
    pthread_mutex_unlock(&identity);
    return rc;
}

/* ---------- code of our own in the game, see overlay.c ---------- */

const int SYS_MAP_ANON = 0x1000;

int sys_symbols(int pid, const char *name, uint64_t *out, int max) {
    static const char *const libs[] = { "libkernel.sprx", "libkernel_sys.sprx", "libkernel_web.sprx", "libScePad.sprx", "libSceVideoOut.sprx", "libSceAgc.sprx", "libSceGnmDriver.sprx", "libSceGnmDriverForNeoMode.sprx", "libSceLibcInternal.sprx" };
    int n = 0;
    for (size_t i = 0; i < sizeof libs / sizeof *libs && n < max; i++) {
        uint32_t h = 0;
        uint64_t at = 0;
        pthread_mutex_lock(&identity);
        if (kernel_dynlib_handle(pid, libs[i], &h) == 0) at = (uint64_t)kernel_dynlib_dlsym(pid, h, name);
        pthread_mutex_unlock(&identity);
        if (at && !(at >> 47)) out[n++] = at;
    }
    return n;
}
uint64_t sys_symbol(int pid, const char *name) { uint64_t at; return sys_symbols(pid, name, &at, 1) ? at : 0; }

/* A game may not ask for memory that runs, so the kernel's note about this piece of memory is changed. The list
 * of these notes is the game's own and changes while it runs; so it is stopped for that moment, by a signal and
 * not as a debugger. */
int sys_runnable(int pid, uint64_t a, size_t len) {
    const int rw = PROT_READ | PROT_WRITE;
    int rc = -1;
    pthread_mutex_lock(&identity);
    int was = paused_pid == pid;
    if (was || kill(pid, SIGSTOP) == 0) {
        if (!was) usleep(20 * 1000);
        int p = kernel_get_vmem_protection(pid, (intptr_t)a, len);
        if (p > 0 && (p & rw) == rw && kernel_mprotect(pid, (intptr_t)a, len, p | PROT_EXEC) == 0 && kernel_get_vmem_protection(pid, (intptr_t)a, len) == (p | PROT_EXEC)) rc = 0;
        else app_log("overlay: the memory at %llx can't be made to run (it is %d)", (unsigned long long)a, p);
        if (!was) kill(pid, SIGCONT);
    }
    pthread_mutex_unlock(&identity);
    return rc;
}
