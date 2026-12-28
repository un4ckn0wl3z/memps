/* Being the game's debugger, as little of it as watch.c needs. On the console: trace_ps5.c; for the
 * tests on Linux: trace_host.c. All calls come from one thread. */
#pragma once
#include <stdint.h>

enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15, REGS };
typedef struct { uint64_t r[REGS], rip, flags, call; } tr_regs;
typedef struct { int lwp, sig, guard; uint64_t addr; } tr_ev; /* a thread stopped; guard: it touched a page it may not write to */

int  tr_attach(int pid, int *lwp);              /* 0, and the game stands still; lwp may be borrowed */
void tr_detach(int pid);                        /* the game has to stand still, and runs on */
int  tr_wait(int pid, int ms, tr_ev *e);        /* 1, 0: nothing happened, -1: the game is gone */
int  tr_go(int pid, int lwp, int sig);          /* on, after an event of that thread */
int  tr_step(int pid, int lwp);                 /* one instruction of that thread */
void tr_step_off(int lwp);
int  tr_hold(int pid, int lwp);                 /* all threads but this one stay where they are, whatever goes on; the game has to stand still */
void tr_release(int pid);
int  tr_halt(int pid, int lwp);                 /* an event with tr_stop_signal will follow */
int  tr_get(int lwp, tr_regs *r);
int  tr_set(int lwp, const tr_regs *r);
int  tr_prot(int pid, uint64_t page);           /* as mprotect wants it, with bits of the console's own; 0: unknown */
uint64_t tr_gadget(int pid);                    /* a syscall instruction in the game, or 0 */
extern const int tr_stop_signal, tr_trap_signal, tr_mprotect;
