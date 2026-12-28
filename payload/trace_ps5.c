#include "ps5.h"
#include "trace.h"

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <machine/reg.h>
#include <ps5/kernel.h>

const int tr_stop_signal = SIGSTOP, tr_trap_signal = SIGTRAP, tr_mprotect = SYS_mprotect;

static int pt(int what, int id, void *addr, int data) {
    pthread_mutex_lock(&identity);
    int rc = ptrace_as_debugger(what, id, addr, data), e = errno;
    pthread_mutex_unlock(&identity);
    errno = e;
    return rc;
}

static int wait_for(int pid, int ms, int *status) {
    for (int us = 0;; us += us < 2000 ? 50 : 500) {
        int r = waitpid(pid, status, WNOHANG | WUNTRACED);
        if (r == pid) return WIFSTOPPED(*status) ? 1 : -1;
        if (r < 0 && errno != EINTR) return -1;
        if (us >= ms * 1000) return 0;
        usleep(us < 2000 ? 50 : 500);
    }
}

int tr_attach(int pid, int *lwp) {
    int st;
    pthread_mutex_lock(&identity);
    ptrace_let_go();
    traced_pid = pid; /* no other writing as a debugger meanwhile */
    pthread_mutex_unlock(&identity);
    if (pt(PT_ATTACH, pid, NULL, 0) != 0) { app_log("watch: can't attach (%s)", strerror(errno)); traced_pid = 0; return -1; }
    if (wait_for(pid, 1000, &st) != 1) { app_log("watch: the game didn't stop"); app_continue(pid); pt(PT_DETACH, pid, NULL, 0); traced_pid = 0; return -1; }
    app_continue(pid);
    struct ptrace_lwpinfo li;
    memset(&li, 0, sizeof li);
    if (pt(PT_LWPINFO, pid, &li, sizeof li) != 0 || !li.pl_lwpid) { tr_detach(pid); return -1; }
    *lwp = li.pl_lwpid;
    return 0;
}

void tr_detach(int pid) {
    app_continue(pid);
    if (pt(PT_DETACH, pid, NULL, 0) != 0) app_log("watch: the game could not be let go (%s)", strerror(errno));
    traced_pid = 0;
}

int tr_wait(int pid, int ms, tr_ev *e) {
    int st, r = wait_for(pid, ms, &st);
    if (r != 1) return r;
    struct ptrace_lwpinfo li;
    memset(&li, 0, sizeof li);
    memset(e, 0, sizeof *e);
    e->sig = WSTOPSIG(st);
    if (pt(PT_LWPINFO, pid, &li, sizeof li) != 0) return -1;
    e->lwp = li.pl_lwpid;
    if ((e->sig == SIGSEGV || e->sig == SIGBUS) && li.pl_flags & PL_FLAG_SI) { e->guard = 1; e->addr = (uint64_t)li.pl_siginfo.si_addr; }
    return 1;
}

int  tr_go(int pid, int lwp, int sig) { (void)lwp; return pt(PT_CONTINUE, pid, (void *)1, sig); } /* all threads stop and go together */
int  tr_step(int pid, int lwp) { (void)pid; return pt(PT_STEP, lwp, (void *)1, 0); }
void tr_step_off(int lwp) { pt(PT_CLEARSTEP, lwp, NULL, 0); }
int  tr_halt(int pid, int lwp) { (void)lwp; return kill(pid, SIGSTOP); }

int tr_get(int lwp, tr_regs *o) {
    struct reg r;
    memset(&r, 0, sizeof r);
    if (pt(PT_GETREGS, lwp, &r, 0) != 0) return -1;
    *o = (tr_regs){ .r = { r.r_rax, r.r_rcx, r.r_rdx, r.r_rbx, r.r_rsp, r.r_rbp, r.r_rsi, r.r_rdi, r.r_r8, r.r_r9, r.r_r10, r.r_r11, r.r_r12, r.r_r13, r.r_r14, r.r_r15 }, .rip = (uint64_t)r.r_rip, .flags = (uint64_t)r.r_rflags };
    return 0;
}

int tr_set(int lwp, const tr_regs *i) {
    struct reg r;
    memset(&r, 0, sizeof r);
    if (pt(PT_GETREGS, lwp, &r, 0) != 0) return -1; /* the segments stay */
    r.r_rax = i->r[RAX]; r.r_rcx = i->r[RCX]; r.r_rdx = i->r[RDX]; r.r_rbx = i->r[RBX]; r.r_rsp = i->r[RSP]; r.r_rbp = i->r[RBP]; r.r_rsi = i->r[RSI]; r.r_rdi = i->r[RDI];
    r.r_r8 = i->r[R8]; r.r_r9 = i->r[R9]; r.r_r10 = i->r[R10]; r.r_r11 = i->r[R11]; r.r_r12 = i->r[R12]; r.r_r13 = i->r[R13]; r.r_r14 = i->r[R14]; r.r_r15 = i->r[R15];
    r.r_rip = (int64_t)i->rip;
    r.r_rflags = (int64_t)i->flags;
    return pt(PT_SETREGS, lwp, &r, 0);
}

/* With the bits for the graphics chip: without them it couldn't use the page any more. */
int tr_prot(int pid, uint64_t page) {
    pthread_mutex_lock(&identity);
    int p = kernel_get_vmem_protection(pid, (intptr_t)page, SYS_PAGE);
    pthread_mutex_unlock(&identity);
    return p > 0 && (p & 3) == 3 ? p : 0;
}

/* Inside getpid of the game's own libkernel, since system calls may only come from there. */
uint64_t tr_gadget(int pid) {
    uint64_t at = 0;
    uint8_t b[32];
    pthread_mutex_lock(&identity);
    const uint32_t from[] = { 0x1, 0x2001 };
    for (int i = 0; i < 2 && !at; i++) at = (uint64_t)kernel_dynlib_resolve(pid, from[i], "HoLVWNanBBc");
    pthread_mutex_unlock(&identity);
    if (!at) return 0;
    if (sys_read(pid, at, b, sizeof b) == sizeof b) for (int k = 0; k + 1 < (int)sizeof b; k++) if (b[k] == 0x0f && b[k + 1] == 0x05) return at + (uint64_t)k;
    return at + 0xa; /* the system's code can't be read; it is there on all known firmwares */
}
