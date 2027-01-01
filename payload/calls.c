/* Who calls this, and with what: a hook that only writes down. "Who writes" has to stop the game as a debugger,
 * and a real game is odd afterwards; this doesn't stop it. But one has to know the place in the code already.
 *
 * At the place comes a jump to code of our own (hook.c), which puts the registers into a ring of entries and
 * goes on with what was there. memps reads the ring many times a second and collects what is new.
 *
 * The ring needs memory that the game can write to and doesn't use. Asking it for some would take a debugger
 * again. But the variables of a module end somewhere within a page, and what is left of that page belongs to
 * nobody. Where they end isn't told, so it is worked out: memps looks through all code for the last place that
 * is used there, keeps away from it, and takes only zeros, as close to the end of the page as possible.
 *
 * Only by the user's own hand: an AI can ask for it, and he starts it on the page. Never saved. */
#include "app.h"
#include "asm.h"
#include "code.h"
#include "hook.h"

#include <ctype.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define HEAD    64            /* count, and a mark */
#define ENTRY   128
#define MOST    64            /* entries in the ring */
#define SPOTS   97            /* the place, and up to 96 gaps */
#define LONGEST 640           /* behind the last function */
#define ROWS    1000
#define CALLERS 200
#define ALSO    4
static const char MARK[16] = "memps:calls:1";

enum { F_RDI, F_RSI, F_RDX, F_RCX, F_R8, F_R9, F_RAX, F_RBX, F_RBP, F_R12, F_R13, F_R14, F_R15, F_X0, F_RET, F_SEQ, FIELDS };
static const char *const NAMES[] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9", "rax", "rbx", "rbp", "r12", "r13", "r14", "r15" };

typedef struct { uint64_t f[FIELDS]; uint32_t ms; } row_t;
typedef struct { uint64_t ret; uint32_t n, first, last; row_t row; } caller_t;
typedef struct { char place[300], when[120], also[300], name[200]; int seconds; } wish_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, one = PTHREAD_MUTEX_INITIALIZER; /* one: starting and ending */
static pthread_t       worker;
static int             started, of, nq, slots, nrows, ncallers, nalso, asked;
static uint64_t        ring, total, lost;
static uint32_t        ms;
static wish_t          now, wish;    /* what runs or ran; what an AI asks for */
static char            also_name[ALSO][64], said[200], here[72];
static row_t           rows[ROWS];   /* the last ones, in a ring as well */
static caller_t        callers[CALLERS];
static piece_t         q[SPOTS];
static atomic_int      busy, stop;
static atomic_ullong   from, to;     /* where the jump is */
static struct timespec begun;

static uint32_t since(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((t.tv_sec - begun.tv_sec) * 1000 + (t.tv_nsec - begun.tv_nsec) / 1000000);
}
int calls_busy(void) { return atomic_load(&busy); }
int calls_asked(void) { pthread_mutex_lock(&lock); int y = asked; pthread_mutex_unlock(&lock); return y; }
int calls_at(uint64_t a, uint64_t end) { uint64_t f = atomic_load(&from), t = atomic_load(&to); return f && a < t && f < end; }

/* ---------- memory for the ring ---------- */

typedef struct { uint64_t lo, hi, last; } used_t;
static void uses(void *me, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *at, uint64_t first) {
    used_t *u = me;
    size_t i = *at;
    while (i < own) {
        ZydisDecodedInstruction in;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b + i, n - i, &in))) { i++; continue; }
        if (a + i >= first && in.attributes & ZYDIS_ATTRIB_HAS_MODRM && in.raw.modrm.mod == 0 && in.raw.modrm.rm == 5) {
            uint64_t t = a + i + in.length + (uint64_t)in.raw.disp.value;
            if (t >= u->lo && t < u->hi && t > u->last) u->last = t;
        }
        i += in.length;
    }
    *at = i - own;
}

static size_t write_data(int pid, uint64_t a, const void *b, size_t n) { size_t w = sys_write(pid, a, b, n); return w == n ? w : sys_write_fixed(pid, a, b, n); }

/* The last page of the variables of the module with a in it, into b. From *top to *end nothing is used by its code.
 * *exact: the module itself says so; otherwise the last thing used may be the beginning of something longer. */
static int tail(int pid, uint64_t a, uint8_t *b, uint64_t *top, uint64_t *end, int *exact, char *err, size_t cap) {
    static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER;
    static int      was;         /* the search through the code is only done once for a game */
    static uint64_t was_end, was_last;
    int n = 0, nm = 0;
    mod_t *mods = mod_list(pid, &nm);
    const mod_t *m = mods ? mod_in(mods, nm, a) : NULL;
    map_t *maps = sys_maps(pid, &n);
    int rc = -1;
    *end = 0;
    *exact = 0;
    snprintf(err, cap, "this game leaves no free memory next to its variables");
    pthread_mutex_lock(&once);
    if (!m || m->system || !maps) goto out;
    if ((m->base + m->size) % SYS_PAGE) { /* it says itself where it ends */
        *top = m->base + m->size;
        *end = (*top + SYS_PAGE - 1) / SYS_PAGE * SYS_PAGE;
        for (int i = 0; i < n; i++) *exact |= maps[i].start < *end && maps[i].end >= *end && maps[i].prot & MAP_W;
    }
    if (!*exact) { /* or that is the end of something that isn't in memory: then the last page that is */
        *end = 0;
        for (int i = 0; i < n; i++) if (maps[i].prot & MAP_W && !(maps[i].prot & MAP_X) && maps[i].end > m->base && maps[i].start < m->base + m->size) {
            uint64_t e = maps[i].end < m->base + m->size ? maps[i].end : m->base + m->size;
            if (e > *end) *end = e;
        }
        if (!*end) goto out;
        *top = *end - SYS_PAGE;
    }
    if (sys_read(pid, *end - SYS_PAGE, b, SYS_PAGE) != SYS_PAGE) goto out;
    if (was != pid || was_end != *end) {
        used_t u[SWEEPERS];
        void *me[SWEEPERS];
        atomic_int no = 0;
        atomic_ullong d, t;
        for (int i = 0; i < SWEEPERS; i++) { u[i] = (used_t){ *end - SYS_PAGE, *end, 0 }; me[i] = &u[i]; }
        const char *bad = code_sweep(pid, 1, uses, me, &no, &d, &t);
        if (bad) { snprintf(err, cap, "%s", bad); goto out; }
        was = pid;
        was_end = *end;
        was_last = 0;
        for (int i = 0; i < SWEEPERS; i++) if (u[i].last > was_last) was_last = u[i].last;
        app_log("room: the game's variables are used up to %llx, the page ends at %llx", (unsigned long long)was_last, (unsigned long long)*end);
    }
    if (was_last + 64 > *top) *top = was_last + 64;
    rc = 0;
out:
    pthread_mutex_unlock(&once);
    free(maps);
    free(mods);
    return rc;
}
/* How many bytes before `end` are zero and may be taken. */
static size_t zeros(const uint8_t *b, uint64_t top, uint64_t end, uint64_t page_end, int exact) {
    size_t z = 0, at = (size_t)(SYS_PAGE - (page_end - end));
    while (z < at && !b[at - 1 - z]) z++;
    if (end - z > top) top = end - z;
    return end <= top ? 0 : exact ? end - top : (end - top) / 4 * 3;
}
/* A ring of an earlier time in this page: how many entries, or 0. */
static int ring_in(const uint8_t *b) {
    for (int k = MOST; k >= 4; k /= 2) {
        size_t size = HEAD + (size_t)k * ENTRY;
        if (size < SYS_PAGE && !memcmp(b + SYS_PAGE - size + 16, MARK, sizeof MARK)) return k;
    }
    return 0;
}

/* Sets ring and slots. */
static int find_room(int pid, uint64_t a, char *err, size_t cap) {
    uint8_t *b = malloc(SYS_PAGE);
    uint64_t top, end;
    int exact, k, rc = -1;
    if (b && tail(pid, a, b, &top, &end, &exact, err, cap) == 0) {
        snprintf(err, cap, "this game leaves no free memory next to its variables, so calls can't be written down");
        size_t free_bytes = zeros(b, top, end, end, exact);
        if ((k = ring_in(b))) { slots = k; ring = end - HEAD - (uint64_t)k * ENTRY; rc = 0; } /* the same place again */
        for (k = MOST; k >= 4 && rc; k /= 2) if (HEAD + (size_t)k * ENTRY <= free_bytes) { slots = k; ring = end - HEAD - (uint64_t)k * ENTRY; rc = 0; }
    }
    free(b);
    return rc;
}

/* A smaller place of the same kind for overlay.c, as far from the end as it goes, so that the ring still finds room
 * behind it. One that begins with this mark is taken again. */
uint64_t calls_box(int pid, uint64_t a, size_t size, const char mark[16], char *err, size_t cap) {
    uint8_t *b = malloc(SYS_PAGE);
    uint64_t top, end, at = 0;
    int exact;
    if (b && tail(pid, a, b, &top, &end, &exact, err, cap) == 0) {
        for (size_t i = 0; !at && i + size <= SYS_PAGE; i += 64) if (!memcmp(b + i, mark, 16)) at = end - SYS_PAGE + i;
        int k = ring_in(b);
        uint64_t to = k ? end - HEAD - (uint64_t)k * ENTRY : end;
        size_t room = zeros(b, top, to, end, exact), most = HEAD + MOST * ENTRY + size + 64;
        if (!at && room >= size + 64) at = (to - (!k && room > most ? most : room) + 63) & ~63ull;
        if (!at) snprintf(err, cap, "this game leaves no free memory next to its variables");
    }
    free(b);
    return at;
}

/* ---------- the code ---------- */

typedef struct { char b[6000]; size_t n; int labels; const char *bad; } text_t;
static void put(text_t *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(text_t *t, const char *fmt, ...) {
    va_list v;
    va_start(v, fmt);
    int n = vsnprintf(t->b + t->n, sizeof t->b - t->n, fmt, v);
    va_end(v);
    if (n < 0 || t->n + (size_t)n + 2 > sizeof t->b) { t->bad = "that is too long"; return; }
    t->n += (size_t)n;
    t->b[t->n++] = '\n';
    t->b[t->n] = 0;
}

static int hexnum(const char **s, unsigned long *v) {
    char *end;
    if (!isxdigit((unsigned char)**s)) return -1;
    *v = strtoul(*s, &end, 16);
    *s = end;
    return *v > 0x7fffffff ? -1 : 0;
}

/* rsi+20 is what lies at rsi+20, and [rsi+60]+8 what lies 8 behind where the pointer at rsi+60 leads: the way
 * places are written everywhere here. It ends up in rax, or 0 when a pointer on the way can't be one. */
static void fetch(text_t *t, const char *s) {
    static const char *const ok[] = { "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" };
    int open = 0, reg = -1, l = t->labels++;
    while (*s == '[' || *s == ' ') { open += *s == '['; s++; }
    size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
    for (int i = 0; i < 16; i++) if (strlen(ok[i]) == n && !strncasecmp(ok[i], s, n)) reg = i;
    if (reg < 0 || open > 3) { t->bad = "write it as rsi+20 or [rsi+60]+8, with a whole register such as rsi"; return; }
    s += n;
    /* These four were put on the stack or have moved. */
    if (reg == 0) put(t, "mov rax, [rsp+10]"); else if (reg == 2) put(t, "mov rax, [rsp+8]"); else if (reg == 3) put(t, "mov rax, [rsp]");
    else if (reg == 7) put(t, "lea rax, [rsp+A0]"); else put(t, "mov rax, %s", ok[reg]);
    for (;;) {
        unsigned long v = 0;
        while (*s == ' ') s++;
        int minus = *s == '-';
        if (*s == '+' || *s == '-') { s++; while (*s == ' ') s++; if (hexnum(&s, &v)) { t->bad = "an offset can't be read; numbers are in hex"; return; } }
        while (*s == ' ') s++;
        /* An address has nothing in its upper 16 bits and isn't small. That keeps texts, numbers and 0 out, not everything. */
        if (reg != 7) put(t, "rol rax, 10\ntest ax, ax\nror rax, 10\njne no%d\ncmp rax, 10000\njb no%d", l, l); else reg = 0;
        put(t, "mov rax, [rax%c%lX]", minus ? '-' : '+', v);
        if (*s != ']') break;
        s++;
        open--;
    }
    if (*s || open) { t->bad = "the brackets don't fit together"; return; }
    put(t, "jmp ok%d\nno%d: xor eax, eax\nok%d:", l, l, l);
}

static int write_code(text_t *t, const wish_t *w, const char *at_ring, uint64_t off) {
    memset(t, 0, sizeof *t);
    put(t, "lea rsp, [rsp-80]\npushfq\npush rax\npush rcx\npush rdx");
    if (*w->when) { /* ecx = 5, or a place = 5, or != */
        char l[120], *e, *r;
        snprintf(l, sizeof l, "%s", w->when);
        e = strchr(l, '=');
        if (!e || e == l) { t->bad = "write the condition as ecx = 7C407083 or [rsi+60]+8 = 5"; return -1; }
        int no = e[-1] == '!';
        r = e + 1 + (e[1] == '=');
        e[no ? -1 : 0] = 0;
        while (*r == ' ') r++;
        size_t n = strlen(l);
        while (n && l[n - 1] == ' ') l[--n] = 0;
        if (!*r || strlen(r) > 20 || !n) { t->bad = "write the condition as ecx = 7C407083 or [rsi+60]+8 = 5"; return -1; }
        if (strpbrk(l, "[+-")) { fetch(t, l); put(t, "cmp eax, %s", r); }
        else if (!strcasecmp(l, "rsp") || !strcasecmp(l, "esp")) { t->bad = "rsp can't be compared"; return -1; }
        else put(t, "cmp %s, %s", l, r);
        put(t, "%s skip", no ? "je" : "jne");
    }
    put(t, "mov edx, 1\nlock xadd dword ptr [%s+%llX], edx", at_ring, (unsigned long long)off);
    put(t, "mov ecx, edx\nand ecx, %X\nshl ecx, 7\nlea rax, [%s+%llX]\nadd rcx, rax\ninc edx", slots - 1, at_ring, (unsigned long long)off + HEAD);
    put(t, "mov dword ptr [rcx+%X], 0", F_SEQ * 8);
    for (int i = 0; i <= F_R15; i++) if (i != F_RAX && i != F_RCX && i != F_RDX && (i < F_R12 || i - F_R12 >= nalso)) put(t, "mov [rcx+%X], %s", i * 8, NAMES[i]);
    /* rcx and rdx aren't what they were, but fetch() knows, as it takes them from the stack. */
    for (int i = 0; i < nalso; i++) { fetch(t, also_name[i]); put(t, "mov [rcx+%X], rax", (F_R12 + i) * 8); }
    put(t, "mov rax, [rsp+10]\nmov [rcx+%X], rax\nmov rax, [rsp+8]\nmov [rcx+%X], rax\nmov rax, [rsp]\nmov [rcx+%X], rax", F_RAX * 8, F_RCX * 8, F_RDX * 8);
    put(t, "vmovq qword ptr [rcx+%X], xmm0\nvmovss dword ptr [rcx+%X], xmm1", F_X0 * 8, F_SEQ * 8 + 4);
    put(t, "mov rax, [rsp+A0]\nmov [rcx+%X], rax\nmov [rcx+%X], edx", F_RET * 8, F_SEQ * 8);
    if (*w->when) put(t, "skip:");
    put(t, "pop rdx\npop rcx\npop rax\npopfq\nlea rsp, [rsp+80]\nold");
    return t->bad ? -1 : 0;
}

/* ---------- reading along ---------- */

static void take(int pid, uint64_t *done, int *again) {
    static uint8_t b[HEAD + MOST * ENTRY];
    size_t size = HEAD + (size_t)slots * ENTRY;
    uint32_t count, seq;
    if (sys_read(pid, ring, &count, 4) != 4 || (uint32_t)(count - (uint32_t)*done) == 0) return;
    if (sys_read(pid, ring, b, size) != size) return;
    memcpy(&count, b, 4);
    uint32_t new = count - (uint32_t)*done;
    pthread_mutex_lock(&lock);
    uint32_t t = since();
    if (new > (uint32_t)slots) { lost += new - (uint32_t)slots; total += new - (uint32_t)slots; *done += new - (uint32_t)slots; new = (uint32_t)slots; }
    for (; new; new--) {
        const uint8_t *e = b + HEAD + ((uint32_t)*done & (uint32_t)(slots - 1)) * ENTRY;
        row_t r;
        memcpy(&seq, e + F_SEQ * 8, 4);
        if (seq != (uint32_t)*done + 1) { /* being written just now, or already written over */
            if (new <= 8 && !*again) { *again = 1; break; }
            lost++; total++; (*done)++;
            continue;
        }
        memcpy(r.f, e, sizeof r.f);
        r.ms = t;
        rows[nrows++ % ROWS] = r;
        int c = 0;
        while (c < ncallers && callers[c].ret != r.f[F_RET]) c++;
        if (c == ncallers && ncallers < CALLERS) callers[ncallers++] = (caller_t){ .ret = r.f[F_RET], .first = t };
        if (c < ncallers) { callers[c].n++; callers[c].last = t; callers[c].row = r; }
        total++;
        (*done)++;
        *again = 0;
    }
    pthread_mutex_unlock(&lock);
}

static int jump(int pid, int on) { return code_put(pid, q[0].a, on ? q[0].now : q[0].was, q[0].len); }

static void *work(void *arg) {
    (void)arg;
    uint64_t done = 0;
    int again = 0, bad = 0;
    pthread_mutex_lock(&lock);
    int pid = of;
    uint32_t end = (uint32_t)now.seconds * 1000;
    pthread_mutex_unlock(&lock);
    while (!atomic_load(&stop) && since() < end && sys_alive(pid)) {
        usleep(15 * 1000);
        take(pid, &done, &again);
        pthread_mutex_lock(&lock);
        ms = since();
        pthread_mutex_unlock(&lock);
    }
    int alive = sys_alive(pid);
    if (alive) { bad = jump(pid, 0) != 0; usleep(30 * 1000); again = 0; take(pid, &done, &again); again = 1; take(pid, &done, &again); }
    pthread_mutex_lock(&lock);
    snprintf(said, sizeof said, "%s", !alive ? "The game has ended." : bad ? "The jump couldn't be taken back. Close the game before you go on." : total ? "" : "Nothing came through here in that time.");
    app_log("calls: %s, %llu calls from %d places in %.1f s, %llu not read in time%s", here, (unsigned long long)total, ncallers, ms / 1000.0, (unsigned long long)lost, bad ? "; the jump is still there" : "");
    pthread_mutex_unlock(&lock);
    if (!bad) { atomic_store(&from, 0); atomic_store(&to, 0); }
    atomic_store(&busy, 0);
    return NULL;
}

static void end_it(void) { /* with `one` held */
    atomic_store(&stop, 1);
    if (started) pthread_join(worker, NULL);
    started = 0;
}
void calls_stop(void) { atomic_store(&stop, 1); }
void calls_end(void) {
    pthread_mutex_lock(&one);
    end_it();
    pthread_mutex_lock(&lock);
    nrows = ncallers = nq = asked = 0;
    total = lost = 0;
    *here = *said = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
}

static int split_also(const char *s, char *err, size_t cap) {
    nalso = 0;
    while (*s) {
        size_t n = strcspn(s, ",;\r\n"), k = n;
        while (n && *s == ' ') { s++; n--; k--; }
        while (k && s[k - 1] == ' ') k--;
        if (k) {
            if (nalso == ALSO || k >= sizeof *also_name) { snprintf(err, cap, "at most %d places to read along", ALSO); return -1; }
            memcpy(also_name[nalso], s, k);
            also_name[nalso++][k] = 0;
        }
        s += n;
        if (*s) s++;
    }
    return 0;
}

static int wished(wish_t *w, const char *place, const char *when, const char *also, int secs, const char *name, char *err, size_t cap) {
    memset(w, 0, sizeof *w);
    if (secs < 1 || secs > 300) { snprintf(err, cap, "for 1 to 300 seconds"); return -1; }
    if (strlen(place) >= sizeof w->place || strlen(when) >= sizeof w->when || strlen(also) >= sizeof w->also) { snprintf(err, cap, "that is too long"); return -1; }
    strcpy(w->place, place);
    strcpy(w->when, when);
    strcpy(w->also, also);
    snprintf(w->name, sizeof w->name, "%s", name);
    w->seconds = secs;
    return 0;
}

/* Plans it, and with `go` starts it. With `one` held. */
static int set_up(int pid, uint64_t a, const wish_t *w, int go, char *err, size_t cap) {
    static text_t t;
    static asm_t c[ASM_MAX];
    static piece_t p[SPOTS];
    char mod[72];
    int rc = -1, n, had;
    char old[ALSO][64];
    end_it();
    int room = code_in(pid, a) && find_room(pid, a, err, cap) == 0; /* may take a while, so without the lock */
    pthread_mutex_lock(&lock); /* nobody reads while it changes */
    had = nalso;
    memcpy(old, also_name, sizeof old);
    if (!code_in(pid, a) || !mod_text(pid, a, mod, sizeof mod)) snprintf(err, cap, "there is no code of the game at this address");
    else if (!room) ;
    else if (split_also(w->also, err, cap)) ;
    else {
        char in[72];
        strcpy(in, mod);
        *strrchr(in, '+') = 0;
        if (write_code(&t, w, in, ring - mod_base(pid, in))) snprintf(err, cap, "%s", t.bad);
        else if ((n = asm_text(pid, t.b, c, err, cap)) < 0) ;
        else if ((n = hook_plan(pid, a, "asm", NULL, 0, 0, c, n, 1, patch_taken, p, SPOTS, LONGEST, err, cap)) > 0) {
            if (patch_taken(a, a + (uint64_t)p[0].len)) snprintf(err, cap, "there is a change of yours at this place. Remove that one first"); else rc = 0;
        }
        if (rc == 0 && go) {
            static uint8_t zero[HEAD + MOST * ENTRY];
            memset(zero, 0, sizeof zero);
            memcpy(zero + 16, MARK, sizeof MARK);
            size_t size = HEAD + (size_t)slots * ENTRY;
            /* Exactly the same as last time, and still in its gaps: no need to fill new ones. */
            int same = nq > 1 && q[0].a == p[0].a && !strcmp(now.when, w->when) && !strcmp(now.also, w->also);
            for (int k = 1; same && k < nq; k++) { uint8_t is[LONGEST]; same = sys_read(pid, q[k].a, is, (size_t)q[k].len) == (size_t)q[k].len && !memcmp(is, q[k].now, (size_t)q[k].len); }
            if (!same) { memcpy(q, p, sizeof q); nq = n; }
            rc = write_data(pid, ring, zero, size) == size ? 0 : -1;
            for (int k = 1; !rc && !same && k < nq; k++) rc = sys_write_fixed(pid, q[k].a, q[k].now, (size_t)q[k].len) == (size_t)q[k].len ? 0 : -1;
            if (!rc) rc = jump(pid, 1);
            if (rc) snprintf(err, cap, "the console didn't let it be changed; the Log says why");
            else {
                atomic_store(&to, q[0].a + (uint64_t)q[0].len);
                atomic_store(&from, q[0].a);
                now = *w;
                strcpy(here, mod);
                of = pid;
                nrows = ncallers = 0;
                total = lost = ms = 0;
                *said = 0;
                clock_gettime(CLOCK_MONOTONIC, &begun);
                atomic_store(&stop, 0);
                atomic_store(&busy, 1);
                app_log("calls: %s, for %d s; %d pieces of code, %d entries at %llx", mod, w->seconds, nq - 1, slots, (unsigned long long)ring);
                started = pthread_create(&worker, NULL, work, NULL) == 0;
                if (!started) { atomic_store(&busy, 0); jump(pid, 0); atomic_store(&from, 0); snprintf(err, cap, "out of memory"); rc = -1; }
            }
        }
    }
    if (!go) { nalso = had; memcpy(also_name, old, sizeof old); }
    pthread_mutex_unlock(&lock);
    return rc;
}

/* start: 0 only asks for it (an AI), 1 does it. */
int calls_start(int pid, uint64_t a, const char *place, const char *when, const char *also, int secs, const char *name, int start, char *err, size_t cap) {
    wish_t *w = malloc(sizeof *w);
    int rc = w ? wished(w, place, when, also, secs, name, err, cap) : -1;
    pthread_mutex_lock(&one);
    if (rc == 0 && !start && atomic_load(&busy)) { snprintf(err, cap, "one is running now; read it with logged_calls, or ask the user to stop it"); rc = -1; }
    if (rc == 0) rc = set_up(pid, a, w, start, err, cap);
    pthread_mutex_lock(&lock);
    if (rc == 0) { asked = !start; if (!start) wish = *w; }
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
    free(w);
    return rc;
}
void calls_no(void) { pthread_mutex_lock(&lock); asked = 0; pthread_mutex_unlock(&lock); }

static size_t row_text(char *out, const row_t *r) {
    float x, y;
    uint32_t bits = (uint32_t)(r->f[F_SEQ] >> 32);
    memcpy(&x, &r->f[F_X0], 4);
    memcpy(&y, &bits, 4);
    size_t at = (size_t)sprintf(out, "[%u", r->ms);
    for (int i = 0; i <= F_X0; i++) at += (size_t)sprintf(out + at, ",\"%llx\"", (unsigned long long)r->f[i]);
    return at + (size_t)sprintf(out + at, ",\"%.7g\",\"%.7g\"]", (double)x, (double)y);
}

/* n: the last rows; of: only from this caller, or 0. */
int calls_told(uint64_t f, int arg, uint64_t *out, int max) {
    char s[72];
    int n = 0;
    pthread_mutex_lock(&lock);
    mod_text(of, f, s, sizeof s);
    if (*here && !strcmp(s, here)) for (int have = nrows < ROWS ? nrows : ROWS, i = 0; i < have && n < max; i++) {
        const row_t *r = &rows[(nrows - 1 - i + ROWS) % ROWS];
        out[n++] = arg < 4 ? r->f[F_X0] >> (arg == 1 ? 32 : 0) & 0xffffffff : r->f[F_RDI + arg - 4];
    }
    pthread_mutex_unlock(&lock);
    return n;
}
char *calls_json(int n, uint64_t only, size_t *len) {
    pthread_mutex_lock(&lock);
    if (n > ROWS) n = ROWS;
    char *out = malloc((size_t)(CALLERS + n) * 600 + 8000), a[1300], b[800], c[1300], d[700], s[72];
    size_t at = 0;
    if (!out) { pthread_mutex_unlock(&lock); return NULL; }
    if (asked) { json_str(a, sizeof a, wish.place); json_str(b, sizeof b, wish.when); json_str(c, sizeof c, wish.also); json_str(d, sizeof d, wish.name); }
    at += (size_t)sprintf(out, "{\"busy\":%s,\"asked\":", atomic_load(&busy) ? "true" : "false");
    at += asked ? (size_t)sprintf(out + at, "{\"place\":\"%s\",\"when\":\"%s\",\"also\":\"%s\",\"name\":\"%s\",\"seconds\":%d}", a, b, c, d, wish.seconds) : (size_t)sprintf(out + at, "null");
    json_str(b, sizeof b, now.when);
    json_str(d, sizeof d, now.name);
    json_str(c, sizeof c, said);
    at += (size_t)sprintf(out + at, ",\"at\":\"%s\",\"when\":\"%s\",\"name\":\"%s\",\"ms\":%u,\"seconds\":%d,\"calls\":%llu,\"not_read_in_time\":%llu,\"said\":\"%s\",\"fields\":[\"ms\"", here, *here ? b : "", *here ? d : "", ms, *here ? now.seconds : 0, (unsigned long long)total, (unsigned long long)lost, c);
    for (int i = 0; i < F_X0; i++) { json_str(b, sizeof b, i >= F_R12 && i - F_R12 < nalso ? also_name[i - F_R12] : NAMES[i]); at += (size_t)sprintf(out + at, ",\"%s\"", b); }
    at += (size_t)sprintf(out + at, ",\"xmm0 bits\",\"xmm0 float\",\"xmm1 float\"],\"callers\":[");
    for (int i = 0; i < ncallers; i++) {
        mod_text(of, callers[i].ret, s, sizeof s);
        at += (size_t)sprintf(out + at, "%s{\"back_to\":\"%llx\",\"s\":\"%s\",\"calls\":%u,\"first_ms\":%u,\"last_ms\":%u,\"last\":", i ? "," : "", (unsigned long long)callers[i].ret, s, callers[i].n, callers[i].first, callers[i].last);
        at += row_text(out + at, &callers[i].row);
        at += (size_t)sprintf(out + at, "}");
    }
    at += (size_t)sprintf(out + at, "],\"rows\":[");
    int have = nrows < ROWS ? nrows : ROWS, first = have, k = 0;
    for (; first > 0 && k < n; first--) if (!only || rows[(nrows - have + first - 1) % ROWS].f[F_RET] == only) k++;
    for (int i = first, z = 0; i < have; i++) {
        const row_t *r = &rows[(nrows - have + i) % ROWS];
        if (only && r->f[F_RET] != only) continue;
        at += (size_t)sprintf(out + at, "%s[\"%llx\",", z++ ? "," : "", (unsigned long long)r->f[F_RET]);
        at += row_text(out + at, r);
        at += (size_t)sprintf(out + at, "]");
    }
    at += (size_t)sprintf(out + at, "]}");
    pthread_mutex_unlock(&lock);
    *len = at;
    return out;
}
