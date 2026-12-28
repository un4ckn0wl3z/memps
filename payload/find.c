/* Searching the game's code, in two ways:
 *
 *   bytes   a pattern such as 48 8B 40 ?? 89
 *   field   instructions that use an offset of an object, such as [rax+0C]. With a second offset, only
 *           where that one is used close by: thousands use +0C, few use +0C and +10 together.
 *
 * Only reading. For the second way everything is decoded once from end to end, by a few threads. */
#include "code.h"

#include <ctype.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN     (1u << 20)
#define FOUND   20000           /* shown */
#define USES    (1u << 20)      /* of one offset, for each thread */
#define THREADS 4
#define MARGIN  256             /* decoded before a part begins, to fall into step */

typedef struct { uint64_t a; uint8_t reg, rw, size, len; } use_t;
enum { READS = 1, WRITES = 2 };

typedef struct {
    int      pid, field;
    uint8_t  b[64], m[64]; int n;             /* bytes; m 0: any */
    int64_t  off, with; int has_with;         /* field */
    int      rw, size, same, change; uint32_t within;
    char     what[160];
} job_t;
typedef struct { const job_t *j; const map_t *m; int maps; uint64_t from, to; use_t *x, *y; uint32_t nx, ny; int full; } part_t; /* from, to: counted over all areas */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t       worker;
static int             started, of, nfound, capped;
static uint64_t       *found;
static char            what[160], said[120];
static atomic_int      busy, stop;
static atomic_ullong   done, total;

static void add(part_t *p, uint64_t a, int len) {
    if (p->nx == USES) { p->full = 1; return; }
    p->x[p->nx++] = (use_t){ .a = a, .len = (uint8_t)len };
}

static void bytes_in(part_t *p, uint64_t a, const uint8_t *b, size_t n, size_t own) {
    const job_t *j = p->j;
    int key = -1; /* a byte that isn't among the most common */
    for (int i = 0; i < j->n; i++) if (j->m[i] && (key < 0 || (strchr("\x48\x8b\x89\xff\xcc", j->b[key]) && !strchr("\x48\x8b\x89\xff\xcc", j->b[i])))) key = i;
    const uint8_t *q = b + key, *end = b + n;
    while (q < end && (q = memchr(q, j->b[key], (size_t)(end - q)))) {
        size_t at = (size_t)(q - b) - (size_t)key;
        q++;
        if (at >= own) break;
        if (at + (size_t)j->n > n) continue;
        int i = 0;
        while (i < j->n && (!j->m[i] || b[at + (size_t)i] == j->b[i])) i++;
        if (i == j->n) add(p, a + at, j->n);
    }
}

static void use(part_t *p, uint64_t a, const uint8_t *b, size_t n) {
    const job_t *j = p->j;
    ZydisDecodedInstruction in;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b, n, &in, op)) || in.mnemonic == ZYDIS_MNEMONIC_NOP) return;
    for (int k = 0; k < in.operand_count_visible; k++) {
        const ZydisDecodedOperandMem *m = &op[k].mem;
        /* rsp and rbp are the function's own variables; the PS5's compiler keeps the frame in rbp. */
        if (op[k].type != ZYDIS_OPERAND_TYPE_MEMORY || m->type != ZYDIS_MEMOP_TYPE_MEM || m->base == ZYDIS_REGISTER_NONE || m->base == ZYDIS_REGISTER_RIP || m->base == ZYDIS_REGISTER_RSP || m->base == ZYDIS_REGISTER_RBP) continue;
        int64_t d = m->disp.has_displacement ? m->disp.value : 0;
        use_t u = { a, (uint8_t)m->base, (uint8_t)((op[k].actions & ZYDIS_OPERAND_ACTION_MASK_READ ? READS : 0) | (op[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE ? WRITES : 0)), (uint8_t)(op[k].size / 8), in.length };
        if (d == j->off && (!j->rw || u.rw & j->rw) && (!j->size || u.size == j->size)) { if (p->nx < USES) p->x[p->nx++] = u; else p->full = 1; }
        if (j->has_with && d == j->with) { if (p->ny < USES) p->y[p->ny++] = u; else p->full = 1; }
    }
}

/* Decodes b from *at on and stops at `own`; *at is then where the next window goes on. */
static void fields_in(part_t *p, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *at, uint64_t first) {
    size_t i = *at;
    while (i < own) {
        ZydisDecodedInstruction in;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b + i, n - i, &in))) { i++; continue; }
        if (a + i >= first && in.attributes & ZYDIS_ATTRIB_HAS_MODRM && in.raw.modrm.mod != 3) {
            int64_t d = in.raw.disp.size ? in.raw.disp.value : 0;
            if (d == p->j->off || (p->j->has_with && d == p->j->with)) use(p, a + i, b + i, n - i);
        }
        i += in.length;
    }
    *at = i - own;
}

static void *part(void *arg) {
    part_t *p = arg;
    uint8_t *b = calloc(1, WIN + 80), *ok = malloc(WIN / SYS_PAGE + 4);
    uint64_t before = 0;
    for (int i = 0; b && ok && i < p->maps; before += p->m[i].end - p->m[i].start, i++) {
        uint64_t size = p->m[i].end - p->m[i].start;
        if (p->to <= before || p->from >= before + size) continue;
        uint64_t a = p->m[i].start + (p->from > before ? p->from - before : 0), z = p->to < before + size ? p->m[i].start + (p->to - before) : p->m[i].end, first = a;
        size_t carry = 0;
        if (p->j->field && a - p->m[i].start >= MARGIN) a -= MARGIN;
        for (; a < z; a += WIN) {
            if (atomic_load(&stop)) goto out;
            size_t own = z - a < WIN ? (size_t)(z - a) : WIN, n = p->m[i].end - a < own + 64 ? (size_t)(p->m[i].end - a) : own + 64;
            if (!mem_read(p->j->pid, a, b, n, ok) && !sys_alive(p->j->pid)) goto out;
            if (p->j->field) fields_in(p, a, b, n, own, &carry, first); else bytes_in(p, a, b, n, own);
            atomic_fetch_add(&done, own);
        }
    }
out:
    free(b);
    free(ok);
    return NULL;
}

/* A write that depends on what was there: dec [rax+0C], or mov ecx, [rax+0C] and a little later
 * mov [rax+0C], ecx. x has the reads, too, and x[i] is the write. */
static int changes(const use_t *x, uint32_t i) {
    if (!(x[i].rw & WRITES)) return 0;
    if (x[i].rw & READS) return 1;
    for (uint32_t k = i; k-- > 0 && x[i].a - x[k].a <= 0x40;) if (x[k].reg == x[i].reg && x[k].rw & READS && x[k].size == x[i].size) return 1;
    return 0;
}

/* Of the uses of the one offset, those with the other close by; y is sorted by address. */
static int beside(const job_t *j, const use_t *x, const use_t *y, uint32_t ny) {
    uint32_t lo = 0, hi = ny;
    uint64_t from = x->a > j->within ? x->a - j->within : 0;
    while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (y[mid].a < from) lo = mid + 1; else hi = mid; }
    for (; lo < ny && y[lo].a <= x->a + j->within; lo++) if (!j->same || y[lo].reg == x->reg) return 1;
    return 0;
}

static void *work(void *arg) {
    job_t *j = arg;
    int maps = 0, full = 0, n = 0;
    map_t *m = code_areas(j->pid, &maps);
    part_t p[THREADS] = { 0 };
    pthread_t t[THREADS];
    uint64_t sum = 0, *out = malloc(FOUND * sizeof *out);
    use_t *y = NULL;
    uint32_t ny = 0;
    const char *bad = NULL;
    code_ready();
    for (int i = 0; i < maps; i++) sum += m[i].end - m[i].start;
    atomic_store(&total, sum);
    if (!sum) bad = "the game's code wasn't found";
    for (int i = 0; i < THREADS && !bad; i++) {
        p[i] = (part_t){ .j = j, .m = m, .maps = maps, .from = sum / THREADS * (uint64_t)i, .to = i == THREADS - 1 ? sum : sum / THREADS * (uint64_t)(i + 1), .x = malloc(USES * sizeof(use_t)), .y = j->has_with ? malloc(USES * sizeof(use_t)) : NULL };
        if (!p[i].x || (j->has_with && !p[i].y) || !out) bad = "out of memory";
    }
    if (!bad) {
        int on[THREADS];
        for (int i = 0; i < THREADS; i++) if (!(on[i] = pthread_create(&t[i], NULL, part, &p[i]) == 0)) part(&p[i]);
        for (int i = 0; i < THREADS; i++) if (on[i]) pthread_join(t[i], NULL);
        for (int i = 0; i < THREADS; i++) { full |= p[i].full; ny += p[i].ny; }
        if (atomic_load(&stop)) bad = "stopped";
        else if (!sys_alive(j->pid)) bad = "the game is gone";
        else if (j->has_with && !(y = malloc((ny + 1) * sizeof *y))) bad = "out of memory";
    }
    if (!bad) {
        uint32_t k = 0;
        for (int i = 0; y && i < THREADS; i++) { if (p[i].ny) memcpy(y + k, p[i].y, p[i].ny * sizeof *y); k += p[i].ny; }
        for (int i = 0; i < THREADS; i++) for (uint32_t q = 0; q < p[i].nx; q++) {
            if (j->change && !changes(p[i].x, q)) continue;
            if (j->has_with && !beside(j, &p[i].x[q], y, ny)) continue;
            if (n < FOUND) out[n] = p[i].x[q].a;
            n++;
        }
    }
    app_log("code: %s: %s, %d found in %llu MB", j->what, bad ? bad : "done", n, (unsigned long long)sum >> 20);
    for (int i = 0; i < THREADS; i++) { free(p[i].x); free(p[i].y); }
    free(y);
    free(m);
    pthread_mutex_lock(&lock);
    free(found);
    found = out;
    nfound = bad || !out ? 0 : n;
    capped = full;
    of = j->pid;
    snprintf(what, sizeof what, "%s", j->what);
    snprintf(said, sizeof said, "%s", bad ? bad : "");
    pthread_mutex_unlock(&lock);
    free(j);
    atomic_store(&busy, 0);
    return NULL;
}

static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER; /* starting and stopping */

void find_stop(void) {
    pthread_mutex_lock(&one);
    atomic_store(&stop, 1);
    if (started) { pthread_join(worker, NULL); started = 0; }
    pthread_mutex_lock(&lock);
    free(found);
    found = NULL;
    nfound = 0;
    *what = *said = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
}
void find_cancel(void) { atomic_store(&stop, 1); }

static int begin(job_t *j) {
    pthread_mutex_lock(&one);
    if (atomic_exchange(&busy, 1)) { pthread_mutex_unlock(&one); free(j); return -1; }
    if (started) { pthread_join(worker, NULL); started = 0; }
    atomic_store(&stop, 0);
    atomic_store(&done, 0);
    atomic_store(&total, 0);
    started = pthread_create(&worker, NULL, work, j) == 0;
    if (!started) { atomic_store(&busy, 0); free(j); }
    int rc = started ? 0 : -1;
    pthread_mutex_unlock(&one);
    return rc;
}

/* 0, or -1 with *err. */
int find_bytes(int pid, const char *text, const char **err) {
    job_t *j = calloc(1, sizeof *j);
    int fixed = 0;
    *err = "write bytes in hex, ?? for any: 48 8B 40 ?? 89";
    if (!j) return -1;
    j->pid = pid;
    for (const char *s = text; *s;) {
        if (isspace((unsigned char)*s)) { s++; continue; }
        if (j->n == (int)sizeof j->b) { *err = "at most 64 bytes"; free(j); return -1; }
        if (*s == '?') { s += s[1] == '?' ? 2 : 1; j->n++; continue; }
        unsigned v;
        if (!isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1]) || sscanf(s, "%2x", &v) != 1) { free(j); return -1; }
        j->b[j->n] = (uint8_t)v;
        j->m[j->n++] = 1;
        fixed++;
        s += 2;
    }
    while (j->n && !j->m[j->n - 1]) j->n--;
    if (fixed < 2) { *err = "at least two bytes have to be known"; free(j); return -1; }
    int at = snprintf(j->what, sizeof j->what, "bytes");
    for (int i = 0; i < j->n && at < 150; i++) at += snprintf(j->what + at, sizeof j->what - (size_t)at, j->m[i] ? " %02X" : " ??", j->b[i]);
    *err = "a search is running already";
    return begin(j);
}

static int offset(const char *s, int64_t *v) {
    char *e;
    int neg = *s == '-';
    if (*s == '-' || *s == '+') s++;
    if (!isxdigit((unsigned char)*s)) return -1;
    unsigned long long x = strtoull(s, &e, 16);
    if (*e || x > 0x7fffffff) return -1;
    *v = neg ? -(int64_t)x : (int64_t)x;
    return 0;
}

int find_field(int pid, const char *off, int writes, int size, const char *with, int within, int same, const char **err) {
    job_t *j = calloc(1, sizeof *j);
    if (!j) { *err = "out of memory"; return -1; }
    *j = (job_t){ .pid = pid, .field = 1, .rw = writes == 1 ? WRITES : writes == 2 ? READS : 0, .size = size, .same = same, .change = writes == 3, .within = (uint32_t)(within < 1 ? 0x100 : within > 0x4000 ? 0x4000 : within) };
    j->has_with = *with != 0;
    if (offset(off, &j->off) || (j->has_with && offset(with, &j->with))) { *err = "write the offset in hex, such as 0C"; free(j); return -1; }
    int at = snprintf(j->what, sizeof j->what, "%s [reg+%llX]", writes == 1 ? "writes to" : writes == 2 ? "reads of" : writes == 3 ? "changes of" : "uses of", (unsigned long long)j->off);
    if (size) at += snprintf(j->what + at, sizeof j->what - (size_t)at, ", %d bytes", size);
    if (j->has_with) snprintf(j->what + at, sizeof j->what - (size_t)at, ", with +%llX%s within %X", (unsigned long long)j->with, same ? " of the same register" : "", j->within);
    *err = "a search is running already";
    return begin(j);
}

char *find_json(int from, int n, size_t *len) {
    uint64_t a[100];
    if (n < 1 || n > 100) n = 50;
    pthread_mutex_lock(&lock);
    int k = 0, pid = of, all = nfound, full = capped;
    char w[160], s[120];
    for (int i = from < 0 ? 0 : from; found && i < all && i < FOUND && k < n; i++) a[k++] = found[i];
    snprintf(w, sizeof w, "%s", what);
    snprintf(s, sizeof s, "%s", said);
    pthread_mutex_unlock(&lock);
    size_t rn = 0;
    char *rows = code_rows(pid, a, k, &rn), *out = rows ? malloc(rn + 700) : NULL;
    if (out) *len = (size_t)sprintf(out, "{\"busy\":%s,\"done\":%llu,\"total\":%llu,\"what\":\"%s\",\"said\":\"%s\",\"count\":%d,\"capped\":%s,\"rows\":%s}", atomic_load(&busy) ? "true" : "false", atomic_load(&done), atomic_load(&total), w, s, all, full ? "true" : "false", rows);
    free(rows);
    return out;
}
