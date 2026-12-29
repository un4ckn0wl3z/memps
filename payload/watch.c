/* Who writes to this value? Cheat Engine's "find out what writes to this address".
 *
 * The debug registers, which would be the simple way, are switched off on firmware 14. So the page
 * the value lies in is made read-only for a while. Every write to it then stops the game, memps looks
 * where the write came from, lets that one instruction through, and closes the page again. That is how
 * ps5debug-NG does it, too. All other values on that page cost time as well, so a busy page makes the
 * game crawl; it ends by itself after a while. Works on games with locked code, too, but then only
 * the address of the instruction is known. */
#include "app.h"
#include "code.h"
#include "trace.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SEEN    32
#define SECONDS 30
#define FAULTS  60000
#define ENOUGH  400 /* writes to the value itself */
enum { W = 2 };

typedef struct { uint64_t rip; int times; uint64_t was, is; tr_regs r; } seen_t;
typedef struct { int pid, len; uint64_t addr; } job_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, one = PTHREAD_MUTEX_INITIALIZER;
static pthread_t   worker;
static int         started;
static atomic_int spent; /* the game that was stopped last: a real one has to be started anew then */
static atomic_int  busy, stop, faults, left;
static seen_t      seen[SEEN];
static int         nseen, of, vlen;
static uint64_t    vaddr;
static char        said[200];

/* Runs until the thread did its one instruction. The others are held, but some may have been about to report
 * something; what they ran into, they will run into again. */
static int halted; /* the stop signal came while a thread did its step */
static int one_step(int pid, int lwp) {
    tr_ev e;
    tr_regs at;
    uint64_t from = tr_get(lwp, &at) == 0 ? at.rip : 0;
    int again = 0;
    if (tr_step(pid, lwp) != 0) return -1;
    for (int quiet = 0, events = 0; quiet < 100 && events < 4000;) {
        int r = tr_wait(pid, 20, &e);
        if (r < 0) return -1;
        if (!r) { quiet++; continue; }
        events++;
        if (e.lwp == lwp && e.sig == tr_trap_signal) { tr_step_off(lwp); return 0; }
        /* A fault can always be dropped here: the instruction runs again and runs into it again. */
        int ours = e.sig == SIGSEGV || e.sig == SIGBUS || e.sig == tr_stop_signal || e.sig == tr_trap_signal;
        if (e.sig == tr_stop_signal) halted = 1;
        /* In a game with many threads an older signal of this one can come first: a write that it had already
         * run into, or the stop. Whether the step was done is told by where the thread is now. */
        if (e.lwp == lwp && ours) {
            if (tr_get(lwp, &at) != 0) return -1;
            if (at.rip != from) { tr_step_off(lwp); return 0; }
            if (++again > 50) { app_log("watch: signal %d at %llx again and again", e.sig, (unsigned long long)from); tr_step_off(lwp); return -2; }
            if (tr_step(pid, lwp) != 0) return -1;
            continue;
        }
        if (e.lwp == lwp) { app_log("watch: signal %d (%llx) instead of a step", e.sig, (unsigned long long)e.addr); tr_step_off(lwp); return -2; }
        if (tr_go(pid, e.lwp, ours ? 0 : e.sig) != 0) return -1;
    }
    /* It didn't come back, so stop it by force: a running game can't be put right. */
    app_log("watch: a step took too long");
    tr_step_off(lwp);
    tr_release(pid);
    tr_halt(pid, lwp);
    for (int i = 0; i < 50; i++) if (tr_wait(pid, 20, &e) == 1) break;
    return -1;
}

/* The borrowed thread calls mprotect for us and is put back as it was. */
static int protect(int pid, int lwp, uint64_t gadget, uint64_t page, int prot) {
    tr_regs was, r;
    if (tr_get(lwp, &was) != 0) return -1;
    r = was;
    r.rip = gadget;
    r.r[RAX] = (uint64_t)tr_mprotect;
    r.r[RDI] = page;
    r.r[RSI] = SYS_PAGE;
    r.r[RDX] = (uint64_t)prot;
    r.flags &= ~0x500ull;
    r.call = ~0ull;
    if (tr_set(lwp, &r) != 0) return -1;
    int rc = one_step(pid, lwp);
    if (rc == 0 && (tr_get(lwp, &r) != 0 || r.rip < gadget + 2 || r.rip > gadget + 8 || r.r[RAX] != 0)) {
        app_log("watch: mprotect: rip %llx (%llx), rax %llx", (unsigned long long)r.rip, (unsigned long long)gadget, (unsigned long long)r.r[RAX]);
        rc = -1;
    }
    if (tr_set(lwp, &was) != 0) rc = -1;
    return rc;
}

/* How many bytes the instruction writes. */
static int width(int pid, uint64_t rip, int none) {
    uint8_t b[16];
    ZydisDecodedInstruction in;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    size_t got = sys_read(pid, rip, b, 15);
    if (!got || !ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b, got, &in, op))) return none;
    for (int i = 0; i < in.operand_count; i++) if (op[i].type == ZYDIS_OPERAND_TYPE_MEMORY && op[i].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) return op[i].size / 8 ? op[i].size / 8 : none;
    return none;
}

/* With all other threads held meanwhile. */
static int protect_alone(int pid, int lwp, uint64_t gadget, uint64_t page, int prot) {
    if (tr_hold(pid, lwp) != 0) app_log("watch: the other threads could not be held");
    int rc = protect(pid, lwp, gadget, page, prot);
    tr_release(pid);
    return rc;
}

static uint64_t value(int pid, uint64_t a, int len) { uint64_t v = 0; sys_read(pid, a, &v, (size_t)len); return v; }

static void saw(const tr_regs *r, uint64_t was, uint64_t is) {
    pthread_mutex_lock(&lock);
    int i = 0;
    while (i < nseen && seen[i].rip != r->rip) i++;
    if (i < SEEN) {
        if (i == nseen) { nseen++; seen[i] = (seen_t){ .rip = r->rip }; }
        seen[i].times++;
        seen[i].was = was;
        seen[i].is = is;
        seen[i].r = *r;
    }
    pthread_mutex_unlock(&lock);
}

static const char *session(const job_t *j) {
    uint64_t page = j->addr & ~(uint64_t)(SYS_PAGE - 1);
    int lwp, pid = j->pid, hits = 0, closed = 0, gone = 0;
    const char *bad = NULL;
    tr_ev e;
    if ((j->addr + (uint64_t)j->len - 1) / SYS_PAGE != j->addr / SYS_PAGE) return "the value lies on the edge of two pages";
    uint64_t gadget = tr_gadget(pid);
    if (!gadget) return "no way to change the page was found in this game";
    int open = tr_prot(pid, page), shut = open & ~W;
    if (!open) return "the page can't be written to anyway";
    if (tr_attach(pid, &lwp) != 0) return "the console didn't let memps be the debugger; the Log says why";
    atomic_store(&spent, pid);
    if (tr_hold(pid, lwp) != 0) { tr_detach(pid); return "the game's threads could not be held; nothing was changed"; }
    if (protect_alone(pid, lwp, gadget, page, shut) == 0) closed = 1; else bad = "the page could not be made read-only";
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    if (closed && tr_go(pid, lwp, 0) != 0) { bad = "the game doesn't go on"; gone = 1; }
    app_log("watch: %llx, %d bytes%s%s", (unsigned long long)j->addr, j->len, bad ? ": " : "", bad ? bad : "");
    while (!bad) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        int s = SECONDS - (int)(t.tv_sec - t0.tv_sec);
        atomic_store(&left, s < 0 ? 0 : s);
        if (s <= 0 || atomic_load(&stop) || hits >= ENOUGH) break;
        if (atomic_load(&faults) >= FAULTS) { bad = "too much else is written on this page"; break; }
        int r = tr_wait(pid, 50, &e);
        if (r < 0) { gone = 1; bad = "the game is gone"; break; }
        if (!r) continue;
        lwp = e.lwp;
        if (!e.guard || (e.addr & ~(uint64_t)(SYS_PAGE - 1)) != page) { /* the game's own business */
            if (tr_go(pid, lwp, e.sig == tr_stop_signal || e.sig == tr_trap_signal ? 0 : e.sig) != 0) { bad = "the game doesn't go on"; gone = 1; }
            continue;
        }
        atomic_fetch_add(&faults, 1);
        if (tr_hold(pid, lwp) != 0) { bad = "the game's threads could not be held"; break; }
        tr_regs regs;
        int near = e.addr < j->addr + (uint64_t)j->len && e.addr + 64 > j->addr, hit = 0;
        uint64_t was = 0;
        if (near && tr_get(lwp, &regs) == 0 && e.addr + (uint64_t)width(pid, regs.rip, j->len) > j->addr) { hit = 1; was = value(pid, j->addr, j->len); }
        if (protect(pid, lwp, gadget, page, open) != 0) { bad = "the page could not be opened for a write"; break; }
        closed = 0;
        if (one_step(pid, lwp) == -1) { bad = "the game could not be led past a write"; break; }
        if (hit) { hits++; saw(&regs, was, value(pid, j->addr, j->len)); }
        if (protect(pid, lwp, gadget, page, shut) != 0) { bad = "the page could not be made read-only again"; break; }
        closed = 1;
        tr_release(pid);
        if (tr_go(pid, lwp, 0) != 0) { bad = "the game doesn't go on"; gone = 1; }
    }
    tr_release(pid); /* after a mistake; nothing is held otherwise */
    if (gone && !sys_alive(pid)) return bad;
    /* Leave it as it was. After the time ran out the game is running, so it has to stop once more. */
    int still = !closed && bad; /* the page is open, and the game stands still */
    if (bad) app_log("watch: %s, after %d writes", bad, atomic_load(&faults));
    halted = 0;
    if (!still) {
        tr_go(pid, lwp, 0); /* in case it stands still after a mistake; does nothing otherwise */
        tr_halt(pid, lwp);
    }
    for (int k = 0; !still && k < 400; k++) {
        int r = tr_wait(pid, 20, &e);
        if (r < 0) return bad ? bad : "the game is gone";
        if (!r) continue;
        lwp = e.lwp;
        if (e.sig == tr_stop_signal) { still = 1; break; }
        int ours = e.guard && (e.addr & ~(uint64_t)(SYS_PAGE - 1)) == page;
        if (ours && closed && protect_alone(pid, lwp, gadget, page, open) == 0) closed = 0;
        if (halted) { still = 1; break; } /* the stop came while the page was opened */
        tr_go(pid, lwp, ours || e.sig == tr_trap_signal ? 0 : e.sig);
    }
    if (closed && still && protect_alone(pid, lwp, gadget, page, open) == 0) closed = 0;
    if (closed) app_log("watch: the page stayed read-only; the game will crash");
    /* Threads that had run into the closed page already have a signal waiting, which the game must not get. */
    if (still) {
        tr_go(pid, lwp, 0);
        for (int k = 0; k < 10; k++) {
            int r = tr_wait(pid, 20, &e);
            if (r < 0) return bad ? bad : "the game is gone";
            if (!r) continue;
            int ours = (e.guard && (e.addr & ~(uint64_t)(SYS_PAGE - 1)) == page) || e.sig == tr_stop_signal || e.sig == tr_trap_signal;
            tr_go(pid, e.lwp, ours ? 0 : e.sig);
            lwp = e.lwp;
        }
        tr_halt(pid, lwp);
        for (int k = 0; k < 200; k++) {
            int r = tr_wait(pid, 20, &e);
            if (r < 0) return bad ? bad : "the game is gone";
            if (!r) continue;
            if (e.sig == tr_stop_signal) break;
            tr_go(pid, e.lwp, e.guard && (e.addr & ~(uint64_t)(SYS_PAGE - 1)) == page ? 0 : e.sig);
        }
    }
    tr_detach(pid);
    return bad;
}

static void *work(void *arg) {
    job_t *j = arg;
    code_ready();
    const char *bad = session(j);
    pthread_mutex_lock(&lock);
    if (bad) snprintf(said, sizeof said, "Stopped: %s.", bad);
    else if (!nseen) snprintf(said, sizeof said, "Nothing wrote to it. Start again, and do in the game what changes the value.");
    else snprintf(said, sizeof said, "Done.");
    app_log("watch: %s %d places, %d writes to the page", said, nseen, atomic_load(&faults));
    pthread_mutex_unlock(&lock);
    free(j);
    atomic_store(&busy, 0);
    return NULL;
}

int watch_start(int pid, uint64_t addr, int len, const char **err) {
    job_t *j = calloc(1, sizeof *j);
    *err = "memps is watching a value already";
    if (!j) return -1;
    if (len > 8) len = 8;
    *j = (job_t){ pid, len, addr };
    pthread_mutex_lock(&one);
    if (atomic_exchange(&busy, 1)) { pthread_mutex_unlock(&one); free(j); return -1; }
    if (started) { pthread_join(worker, NULL); started = 0; }
    pthread_mutex_lock(&lock);
    nseen = 0;
    of = pid;
    vaddr = addr;
    vlen = len;
    *said = 0;
    pthread_mutex_unlock(&lock);
    atomic_store(&stop, 0);
    atomic_store(&faults, 0);
    atomic_store(&left, SECONDS);
    started = pthread_create(&worker, NULL, work, j) == 0;
    if (!started) { atomic_store(&busy, 0); free(j); *err = "out of memory"; }
    int rc = started ? 0 : -1;
    pthread_mutex_unlock(&one);
    return rc;
}

void watch_cancel(void) { atomic_store(&stop, 1); }
int  watch_spent(int pid) { return pid && atomic_load(&spent) == pid; }
int  watch_busy(void) { return atomic_load(&busy); }

void watch_stop(void) {
    pthread_mutex_lock(&one);
    atomic_store(&stop, 1);
    if (started) { pthread_join(worker, NULL); started = 0; }
    pthread_mutex_lock(&lock);
    nseen = 0;
    vaddr = 0;
    *said = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
}

char *watch_json(size_t *len) {
    static const char *const names[REGS] = { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" };
    uint64_t a[SEEN];
    pthread_mutex_lock(&lock);
    int n = nseen, pid = of;
    seen_t *s = malloc(sizeof seen);
    if (s) memcpy(s, seen, sizeof seen);
    char w[200];
    snprintf(w, sizeof w, "%s", said);
    unsigned long long va = vaddr;
    int vl = vlen;
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < n; i++) a[i] = s ? s[i].rip : 0;
    size_t rn = 0, at = 0;
    char *rows = s ? code_rows(pid, a, n, &rn) : NULL, *out = rows ? malloc(rn + 700 + (size_t)n * 700) : NULL;
    if (out) {
        at = (size_t)sprintf(out, "{\"busy\":%s,\"left\":%d,\"faults\":%d,\"a\":\"%llx\",\"len\":%d,\"said\":\"%s\",\"code\":%s,\"rows\":[", atomic_load(&busy) ? "true" : "false", atomic_load(&left), atomic_load(&faults), va, vl, w, rows);
        for (int i = 0; i < n; i++) {
            at += (size_t)sprintf(out + at, "%s{\"times\":%d,\"was\":\"%llx\",\"is\":\"%llx\",\"regs\":{", i ? "," : "", s[i].times, (unsigned long long)s[i].was, (unsigned long long)s[i].is);
            for (int k = 0; k < REGS; k++) at += (size_t)sprintf(out + at, "%s\"%s\":\"%llx\"", k ? "," : "", names[k], (unsigned long long)s[i].r.r[k]);
            at += (size_t)sprintf(out + at, "}}");
        }
        at += (size_t)sprintf(out + at, "]}");
    }
    free(rows);
    free(s);
    *len = at;
    return out;
}
