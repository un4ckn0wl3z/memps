/* What the console-only files share. */
#pragma once
#include "app.h"
#include <pthread.h>

/* For who memps says it is, which counts for the whole process, and for every look into the kernel:
 * the SDK does that through one pipe, and two threads at once would mix up their addresses. */
extern pthread_mutex_t identity;

#define AUTHID_SYSTEM   0x4801000000000013ull
#define AUTHID_COREDUMP 0x4800000000000006ull /* the one that mdbg_call answers to */
#define AUTHID_DEBUGGER 0x4800000000010003ull /* the one that ptrace answers to */

/* All of these want the lock to be held. They return the bytes done; if that is less, *why says why. */
enum { MDBG_READ = 0x12, MDBG_WRITE = 0x13 };
size_t mdbg(unsigned long op, int pid, uint64_t addr, void *buf, size_t len, int *error);
size_t write_mdbg(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why);
size_t write_dmap_much(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why);
size_t write_ptrace(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why);
size_t write_dmap(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why);
size_t write_dmap_fixed(int pid, uint64_t addr, const uint8_t *buf, size_t len, const char **why); /* code and constants */

/* write_ptrace stops the game and leaves it stopped, so that several writes need one stop only. */
void ptrace_let_go(void);
int  ptrace_as_debugger(int what, int pid, void *addr, int data); /* errno says why */
extern int traced_pid; /* watch.c is its debugger just now, and there can be only one */
/* A game that was stopped by a signal is asleep for the system, too, until it is told to go on.
 * Without this it runs, but not all of it. */
void app_continue(int pid);
long __crt_syscall(long, ...); /* in the SDK, in no header */
extern int paused_pid; /* stopped by the user: being let go must not wake it */
