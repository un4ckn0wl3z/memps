/* The same on Linux, where each thread is traced for itself. For the tests. */
#define _GNU_SOURCE
#include "app.h"
#include "trace.h"

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const int tr_stop_signal = SIGSTOP, tr_trap_signal = SIGTRAP, tr_mprotect = SYS_mprotect;
static struct { int id, stopped; } t[256]; /* stopped 3: held */
static int n, asked; /* the thread that tr_halt told to stop, until it has */
static long now_ms(void) { struct timespec c; clock_gettime(CLOCK_MONOTONIC, &c); return c.tv_sec * 1000 + c.tv_nsec / 1000000; }

static int slot(int id) { for (int i = 0; i < n; i++) if (t[i].id == id) return i; if (n < 256) { t[n].id = id; t[n].stopped = 0; return n++; } return 0; }

int tr_attach(int pid, int *lwp) {
    char p[64];
    n = asked = 0;
    snprintf(p, sizeof p, "/proc/%d/task", pid);
    DIR *d = opendir(p);
    for (struct dirent *e; d && (e = readdir(d));) {
        int id = atoi(e->d_name), st;
        if (id <= 0 || ptrace(PTRACE_ATTACH, id, 0, 0) != 0) continue;
        if (waitpid(id, &st, __WALL) == id) t[slot(id)].stopped = 1;
    }
    if (d) closedir(d);
    *lwp = pid;
    return n ? 0 : -1;
}

int tr_wait(int pid, int ms, tr_ev *e) {
    for (long end = now_ms() + ms;;) {
        int st, id = 0;
        for (int i = 0; i < n && id <= 0; i++) if (!t[i].stopped) id = waitpid(t[i].id, &st, __WALL | WNOHANG);
        if (id > 0) {
            if (!WIFSTOPPED(st)) return -1;
            t[slot(id)].stopped = 1;
            siginfo_t si;
            memset(e, 0, sizeof *e);
            e->lwp = id;
            e->sig = WSTOPSIG(st);
            if (e->sig == SIGSTOP && id == asked) asked = 0;
            if (e->sig == SIGSEGV && ptrace(PTRACE_GETSIGINFO, id, 0, &si) == 0) { e->guard = 1; e->addr = (uint64_t)si.si_addr; }
            return 1;
        }
        if (!sys_alive(pid)) return -1;
        if (now_ms() >= end) return 0;
        usleep(200);
    }
}

int  tr_go(int pid, int lwp, int sig) {
    (void)pid;
    int i = slot(lwp);
    t[i].stopped = 0;
    int rc = ptrace(PTRACE_CONT, lwp, 0, (void *)(long)sig) == 0 ? 0 : -1;
    for (int k = 0; k < n; k++) if (t[k].stopped && t[k].stopped != 3) { t[k].stopped = 0; ptrace(PTRACE_CONT, t[k].id, 0, 0); } /* those from tr_attach */
    return rc;
}
int  tr_step(int pid, int lwp) { (void)pid; t[slot(lwp)].stopped = 0; return ptrace(PTRACE_SINGLESTEP, lwp, 0, 0) == 0 ? 0 : -1; }
void tr_step_off(int lwp) { (void)lwp; }
int tr_hold(int pid, int lwp) {
    for (int i = 0; i < n; i++) {
        int st;
        if (t[i].stopped || t[i].id == lwp) continue;
        syscall(SYS_tgkill, pid, t[i].id, SIGSTOP);
        for (;;) {
            if (waitpid(t[i].id, &st, __WALL) != t[i].id || !WIFSTOPPED(st)) break;
            if (WSTOPSIG(st) == SIGSTOP) { t[i].stopped = 3; break; }
            ptrace(PTRACE_CONT, t[i].id, 0, 0); /* it ran into the page, and will do so again */
        }
    }
    return 0;
}
void tr_release(int pid) {
    for (int i = 0; i < n; i++) if (t[i].stopped == 3) {
        /* Two stop signals that wait are one. If tr_hold's took the place of tr_halt's, that one is still owed. */
        if (t[i].id == asked) syscall(SYS_tgkill, pid, asked, SIGSTOP);
        t[i].stopped = 0;
        ptrace(PTRACE_CONT, t[i].id, 0, 0);
    }
}
int  tr_halt(int pid, int lwp) { asked = lwp; return (int)syscall(SYS_tgkill, pid, lwp, SIGSTOP); }

void tr_detach(int pid) {
    for (int i = 0; i < n; i++) {
        int st;
        if (!t[i].stopped) {
            syscall(SYS_tgkill, pid, t[i].id, SIGSTOP);
            while (waitpid(t[i].id, &st, __WALL) == t[i].id && WIFSTOPPED(st) && WSTOPSIG(st) != SIGSTOP) ptrace(PTRACE_CONT, t[i].id, 0, 0);
        }
        ptrace(PTRACE_DETACH, t[i].id, 0, 0);
    }
    n = 0;
}

int tr_get(int lwp, tr_regs *o) {
    struct user_regs_struct r;
    if (ptrace(PTRACE_GETREGS, lwp, 0, &r) != 0) return -1;
    *o = (tr_regs){ .r = { r.rax, r.rcx, r.rdx, r.rbx, r.rsp, r.rbp, r.rsi, r.rdi, r.r8, r.r9, r.r10, r.r11, r.r12, r.r13, r.r14, r.r15 }, .rip = r.rip, .flags = r.eflags, .call = r.orig_rax };
    return 0;
}
int tr_set(int lwp, const tr_regs *i) {
    struct user_regs_struct r;
    if (ptrace(PTRACE_GETREGS, lwp, 0, &r) != 0) return -1;
    r.orig_rax = i->call; /* what an interrupted call goes on with */
    r.rax = i->r[RAX]; r.rcx = i->r[RCX]; r.rdx = i->r[RDX]; r.rbx = i->r[RBX]; r.rsp = i->r[RSP]; r.rbp = i->r[RBP]; r.rsi = i->r[RSI]; r.rdi = i->r[RDI];
    r.r8 = i->r[R8]; r.r9 = i->r[R9]; r.r10 = i->r[R10]; r.r11 = i->r[R11]; r.r12 = i->r[R12]; r.r13 = i->r[R13]; r.r14 = i->r[R14]; r.r15 = i->r[R15];
    r.rip = i->rip;
    r.eflags = i->flags;
    return ptrace(PTRACE_SETREGS, lwp, 0, &r) == 0 ? 0 : -1;
}

int tr_prot(int pid, uint64_t page) { (void)pid; (void)page; return 3; }

uint64_t tr_gadget(int pid) {
    int c = 0;
    uint64_t at = 0;
    map_t *m = sys_maps(pid, &c);
    uint8_t *b = malloc(1 << 20);
    for (int i = 0; m && b && i < c && !at; i++)
        for (uint64_t a = m[i].start; m[i].prot & MAP_X && a < m[i].end && !at; a += 1 << 20) {
            size_t got = sys_read(pid, a, b, m[i].end - a < 1 << 20 ? m[i].end - a : 1 << 20);
            const uint8_t *q = got ? memmem(b, got, "\x0f\x05", 2) : NULL;
            if (q) at = a + (uint64_t)(q - b);
        }
    free(m);
    free(b);
    return at;
}
