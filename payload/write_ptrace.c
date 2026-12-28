/* Writing, way 2: as a debugger (ptrace), the way etaHEN and gdbsrv do it. memps attaches, which stops
 * the whole game, writes, and lets it go. On Windows: DebugActiveProcess, WriteProcessMemory,
 * DebugActiveProcessStop. It is simple and the kernel checks every address, but the first real game
 * it was tried on behaved oddly afterwards. The likely reason, found by the author of ps5-remote-debugger
 * on 13.20: such a stop pauses the game's reading from the disk, and letting go doesn't start it again.
 * The game would be killed if memps ended in between, so all of it happens under the lock. */
#include "ps5.h"

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <ps5/kernel.h>

static int attached;    /* pid, or 0 */
int paused_pid, traced_pid;

long __crt_syscall(long, ...); /* in the SDK, in no header */

int ptrace_as_debugger(int what, int pid, void *addr, int data) {
    if (kernel_set_ucred_authid(getpid(), AUTHID_DEBUGGER) != 0) return -1;
    errno = 0;
    /* Through libkernel, where system calls are allowed to come from. It returns the error itself. */
    int rc = (int)__crt_syscall(SYS_ptrace, what, pid, addr, data), e = errno ? errno : rc;
    kernel_set_ucred_authid(getpid(), AUTHID_SYSTEM);
    errno = e;
    return rc;
}

void ptrace_let_go(void) {
    if (!attached) return;
    int pid = attached;
    attached = 0;
    app_continue(pid);
    if (ptrace_as_debugger(PT_DETACH, pid, NULL, 0) != 0) app_log("write: the game could not be let go (%s)", strerror(errno));
    if (paused_pid == pid) kill(pid, SIGSTOP);
}

static int attach(int pid) {
    if (attached == pid) return 0;
    ptrace_let_go();
    if (ptrace_as_debugger(PT_ATTACH, pid, NULL, 0) != 0) return -1;
    attached = pid;
    for (int i = 0; i < 1000; i++) { /* a second at most */
        int st, r = waitpid(pid, &st, WNOHANG | WUNTRACED);
        if (r == pid && WIFSTOPPED(st)) return 0;
        if (r == pid || (r < 0 && errno != EINTR)) { int e = errno; if (r == pid) attached = 0; else ptrace_let_go(); errno = r == pid ? ESRCH : e; return -1; }
        usleep(1000);
    }
    ptrace_let_go();
    errno = ETIMEDOUT;
    return -1;
}

size_t write_ptrace(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why) {
    struct ptrace_io_desc d = { .piod_op = PIOD_WRITE_D, .piod_offs = (void *)addr, .piod_addr = (void *)(uintptr_t)buf, .piod_len = len };
    *why = "memps is finding out who writes to a value just now";
    if (traced_pid) return 0;
    *why = "can't attach to the game";
    if (attach(pid) != 0) return 0;
    *why = "refused as a debugger, too";
    return ptrace_as_debugger(PT_IO, pid, &d, 0) == 0 ? d.piod_len : 0;
}
