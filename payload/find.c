/* Searching the game's code, in two ways:
 *
 *   bytes   a pattern such as 48 8B 40 ?? 89
 *   field   instructions that use an offset of an object, such as [rax+0C]. With a second offset, only
 *           where that one is used close by: thousands use +0C, few use +0C and +10 together.
 *
 *           Or only where it is counted down: the value is followed from reading to writing.
 *   refs    instructions that use one certain address: a static one, or a function
 *
 * Only reading. For the second way and the third everything is decoded once from end to end, by a few threads. */
#include "code.h"

#include <ctype.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FOUND   20000           /* shown */
#define USES    (1u << 20)      /* of one offset, for each thread */

typedef struct { uint64_t a; uint8_t reg, rw, size, len, down; } use_t;
enum { READS = 1, WRITES = 2 };
enum { ANY, WRITE, READ, CHANGE, DOWN }; /* what is looked for */

typedef struct {
    int      pid, field, refs;
    uint64_t to;                              /* refs: from `to` on, `span` bytes */
    uint32_t span;
    uint8_t  b[64], m[64]; int n;             /* bytes; m 0: any */
    int64_t  off, with; int has_with;         /* field */
    int      access, size, same, both; uint32_t within;
    char     what[160];
} job_t;
/* Where the content of a register came from, for a few instructions after an offset was read. */
typedef struct { uint8_t from, down, base; } held_t; /* from: 1 the offset, 2 the second one; base: of which register */
typedef struct { const job_t *j; use_t *x, *y; uint32_t nx, ny; int full, follow; held_t reg[16]; } part_t;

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

static int gpr(const ZydisDecodedOperand *o) {
    if (o->type != ZYDIS_OPERAND_TYPE_REGISTER) return -1;
    ZydisRegister r = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, o->reg.value);
    return ZydisRegisterGetClass(r) == ZYDIS_REGCLASS_GPR64 ? ZydisRegisterGetId(r) : -1;
}
static int less(const ZydisDecodedOperand *o) { return o->type == ZYDIS_OPERAND_TYPE_IMMEDIATE && o->imm.is_signed && o->imm.value.s < 0; }

/* For counting down: dec and sub, or add of a negative number, at the place itself or on the way
 * from reading to writing: mov ecx, [rax+0C]; lea edx, [rcx-1]; mov [rax+0C], edx. Returns whether the
 * instruction, if it writes to one of the offsets, writes less than was there. */
static int goes_down(part_t *p, const ZydisDecodedInstruction *in, const ZydisDecodedOperand *op) {
    const job_t *j = p->j;
    int n = in->operand_count_visible, to = n ? gpr(&op[0]) : -1, src = n > 1 ? gpr(&op[1]) : -1;
    int minus = in->mnemonic == ZYDIS_MNEMONIC_DEC || (in->mnemonic == ZYDIS_MNEMONIC_SUB && !less(&op[1])) || (in->mnemonic == ZYDIS_MNEMONIC_ADD && less(&op[1]));
    if (n && op[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
        if (minus) return !(in->attributes & ZYDIS_ATTRIB_HAS_LOCK); /* with lock it counts who uses an object */
        if (in->mnemonic != ZYDIS_MNEMONIC_MOV || src < 0 || !p->reg[src].down || p->reg[src].base != (uint8_t)op[0].mem.base) return 0;
        int64_t d = op[0].mem.disp.has_displacement ? op[0].mem.disp.value : 0;
        return (p->reg[src].from & 1 && d == j->off) || (p->reg[src].from & 2 && j->has_with && d == j->with);
    }
    held_t got = { 0, 0, 0 };
    if (to >= 0) {
        if (in->mnemonic == ZYDIS_MNEMONIC_MOV || in->mnemonic == ZYDIS_MNEMONIC_MOVSXD || in->mnemonic == ZYDIS_MNEMONIC_MOVZX || in->mnemonic == ZYDIS_MNEMONIC_MOVSX) {
            if (src >= 0) got = p->reg[src];
            else if (n > 1 && op[1].type == ZYDIS_OPERAND_TYPE_MEMORY && op[1].mem.base != ZYDIS_REGISTER_RIP && op[1].mem.base != ZYDIS_REGISTER_RSP && op[1].mem.base != ZYDIS_REGISTER_RBP) {
                int64_t d = op[1].mem.disp.has_displacement ? op[1].mem.disp.value : 0;
                got.from = (uint8_t)((d == j->off) | (j->has_with && d == j->with) << 1);
                got.base = (uint8_t)op[1].mem.base;
                if (got.from) p->follow = 32;
            }
        } else if (in->mnemonic == ZYDIS_MNEMONIC_XOR && src == to && p->reg[to].down) got = p->reg[to]; /* another branch, for less than nothing */
        else if (minus && p->reg[to].from) { got = p->reg[to]; got.down = 1; }
        else if (in->mnemonic == ZYDIS_MNEMONIC_LEA && op[1].mem.index == ZYDIS_REGISTER_NONE && op[1].mem.disp.has_displacement && op[1].mem.disp.value < 0) {
            ZydisRegister b = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, op[1].mem.base);
            if (ZydisRegisterGetClass(b) == ZYDIS_REGCLASS_GPR64 && p->reg[ZydisRegisterGetId(b)].from) { got = p->reg[ZydisRegisterGetId(b)]; got.down = 1; }
        } else if (in->meta.category == ZYDIS_CATEGORY_CMOV) { got = p->reg[to]; if (src >= 0 && p->reg[src].from) { got.from |= p->reg[src].from; got.down |= p->reg[src].down; got.base = p->reg[src].base; } } /* not below zero */
        else if (!(op[0].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE)) got = p->reg[to];
    }
    for (int k = 0; k < in->operand_count; k++) if (op[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) { int r = gpr(&op[k]); if (r >= 0) p->reg[r] = (held_t){ 0, 0, 0 }; }
    if (to >= 0) p->reg[to] = got;
    if (in->meta.category == ZYDIS_CATEGORY_RET ) { memset(p->reg, 0, sizeof p->reg); p->follow = 0; }
    if (in->meta.category == ZYDIS_CATEGORY_CALL) { static const uint8_t lost[] = { 0, 1, 2, 6, 7, 8, 9, 10, 11 }; for (size_t i = 0; i < sizeof lost; i++) p->reg[lost[i]] = (held_t){ 0, 0, 0 }; }
    return 0;
}

static void use(part_t *p, uint64_t a, const uint8_t *b, size_t n) {
    const job_t *j = p->j;
    ZydisDecodedInstruction in;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b, n, &in, op)) || in.mnemonic == ZYDIS_MNEMONIC_NOP) return;
    int down = j->access == DOWN && goes_down(p, &in, op), rw = j->access == WRITE ? WRITES : j->access == READ ? READS : 0;
    for (int k = 0; k < in.operand_count_visible; k++) {
        const ZydisDecodedOperandMem *m = &op[k].mem;
        /* rsp and rbp are the function's own variables; the PS5's compiler keeps the frame in rbp. */
        if (op[k].type != ZYDIS_OPERAND_TYPE_MEMORY || m->type != ZYDIS_MEMOP_TYPE_MEM || m->base == ZYDIS_REGISTER_NONE || m->base == ZYDIS_REGISTER_RIP || m->base == ZYDIS_REGISTER_RSP || m->base == ZYDIS_REGISTER_RBP) continue;
        int64_t d = m->disp.has_displacement ? m->disp.value : 0;
        use_t u = { a, (uint8_t)m->base, (uint8_t)((op[k].actions & ZYDIS_OPERAND_ACTION_MASK_READ ? READS : 0) | (op[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE ? WRITES : 0)), (uint8_t)(op[k].size / 8), in.length, (uint8_t)down };
        if (d == j->off && (!rw || u.rw & rw) && (!j->size || u.size == j->size)) { if (p->nx < USES) p->x[p->nx++] = u; else p->full = 1; }
        if (j->has_with && d == j->with) { if (p->ny < USES) p->y[p->ny++] = u; else p->full = 1; }
    }
}

/* Data relative to the instruction, jumps and calls, and whole addresses in the instruction. */
static int refers(const job_t *j, uint64_t a, const ZydisDecodedInstruction *in) {
    if (in->attributes & ZYDIS_ATTRIB_HAS_MODRM && in->raw.modrm.mod == 0 && in->raw.modrm.rm == 5 && a + in->length + (uint64_t)in->raw.disp.value - j->to < j->span) return 1;
    for (int k = 0; k < 2; k++) if (in->raw.imm[k].size && (in->raw.imm[k].is_relative ? a + in->length + (uint64_t)in->raw.imm[k].value.s : in->raw.imm[k].size >= 32 ? in->raw.imm[k].value.u : 0) - j->to < j->span) return 1;
    return 0;
}

/* Decodes b from *at on and stops at `own`; *at is then where the next window goes on. */
static void fields_in(part_t *p, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *at, uint64_t first) {
    size_t i = *at;
    while (i < own) {
        ZydisDecodedInstruction in;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b + i, n - i, &in))) { i++; continue; }
        if (p->j->refs) { if (a + i >= first && refers(p->j, a + i, &in)) add(p, a + i, in.length); }
        else if (a + i >= first && in.attributes & ZYDIS_ATTRIB_HAS_MODRM && in.raw.modrm.mod != 3) {
            int64_t d = in.raw.disp.size ? in.raw.disp.value : 0;
            if (d == p->j->off || (p->j->has_with && d == p->j->with)) { use(p, a + i, b + i, n - i); i += in.length; continue; }
        }
        if (p->follow > 0 && a + i >= first) { p->follow--; use(p, a + i, b + i, n - i); if (!p->follow) memset(p->reg, 0, sizeof p->reg); }
        i += in.length;
    }
    *at = i - own;
}

static void window(void *me, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *carry, uint64_t first) {
    part_t *p = me;
    if (p->j->field || p->j->refs) fields_in(p, a, b, n, own, carry, first); else bytes_in(p, a, b, n, own);
}

/* A write that depends on what was there: dec [rax+0C], or mov ecx, [rax+0C] and a little later
 * mov [rax+0C], ecx. x has the reads, too, and x[i] is the write. */
static int changes(const use_t *x, uint32_t i) {
    if (!(x[i].rw & WRITES)) return 0;
    if (x[i].rw & READS) return 1;
    for (uint32_t k = i; k-- > 0 && x[i].a - x[k].a <= 0x40;) if (x[k].reg == x[i].reg && x[k].rw & READS && x[k].size == x[i].size) return 1;
    return 0;
}

static int fits(const job_t *j, const use_t *x, uint32_t i) { return j->access == DOWN ? x[i].down : j->access == CHANGE ? changes(x, i) : j->access == WRITE ? x[i].rw & WRITES : j->access == READ ? x[i].rw & READS : 1; }

/* Of the uses of the one offset, those with the other close by; y is sorted by address. */
static int beside(const job_t *j, const use_t *x, const use_t *y, uint32_t ny) {
    uint32_t lo = 0, hi = ny;
    uint64_t from = x->a > j->within ? x->a - j->within : 0;
    while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (y[mid].a < from) lo = mid + 1; else hi = mid; }
    for (; lo < ny && y[lo].a <= x->a + j->within; lo++) if ((!j->same || y[lo].reg == x->reg) && (!j->both || (fits(j, y, lo) && (!j->size || y[lo].size == j->size)))) return 1;
    return 0;
}

static void *work(void *arg) {
    job_t *j = arg;
    int full = 0, n = 0;
    part_t p[SWEEPERS] = { 0 };
    void *me[SWEEPERS];
    uint64_t *out = malloc(FOUND * sizeof *out);
    use_t *y = NULL;
    uint32_t ny = 0;
    const char *bad = out ? NULL : "out of memory";
    for (int i = 0; i < SWEEPERS && !bad; i++) {
        p[i] = (part_t){ .j = j, .x = malloc(USES * sizeof(use_t)), .y = j->has_with ? malloc(USES * sizeof(use_t)) : NULL };
        me[i] = &p[i];
        if (!p[i].x || (j->has_with && !p[i].y)) bad = "out of memory";
    }
    if (!bad) bad = code_sweep(j->pid, j->field || j->refs, window, me, &stop, &done, &total);
    for (int i = 0; i < SWEEPERS; i++) { full |= p[i].full; ny += p[i].ny; }
    if (!bad && j->has_with && !(y = malloc((ny + 1) * sizeof *y))) bad = "out of memory";
    if (!bad) {
        uint32_t k = 0;
        for (int i = 0; y && i < SWEEPERS; i++) { if (p[i].ny) memcpy(y + k, p[i].y, p[i].ny * sizeof *y); k += p[i].ny; }
        for (int i = 0; i < SWEEPERS; i++) for (uint32_t q = 0; q < p[i].nx; q++) {
            if (!fits(j, p[i].x, q)) continue;
            if (j->has_with && !beside(j, &p[i].x[q], y, ny)) continue;
            if (n < FOUND) out[n] = p[i].x[q].a;
            n++;
        }
    }
    app_log("code: %s: %s, %d found in %llu MB", j->what, bad ? bad : "done", n, (unsigned long long)atomic_load(&total) >> 20);
    for (int i = 0; i < SWEEPERS; i++) { free(p[i].x); free(p[i].y); }
    free(y);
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

int find_refs(int pid, uint64_t a, int span, const char **err) {
    job_t *j = calloc(1, sizeof *j);
    char s[72];
    if (!j) { *err = "out of memory"; return -1; }
    *j = (job_t){ .pid = pid, .refs = 1, .to = a, .span = (uint32_t)(span < 1 ? 1 : span > 0x1000 ? 0x1000 : span) };
    if (!mod_text(pid, a, s, sizeof s)) snprintf(s, sizeof s, "%llx", (unsigned long long)a);
    snprintf(j->what, sizeof j->what, "uses of %s%s", s, j->span > 1 ? " and what follows it" : "");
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

int find_field(int pid, const char *off, int access, int size, const char *with, int within, int same, int both, const char **err) {
    static const char *const words[] = { "uses of", "writes to", "reads of", "changes of", "counting down" };
    job_t *j = calloc(1, sizeof *j);
    if (!j) { *err = "out of memory"; return -1; }
    *j = (job_t){ .pid = pid, .field = 1, .access = access < ANY || access > DOWN ? ANY : access, .size = size, .same = same, .both = both, .within = (uint32_t)(within < 1 ? 0x100 : within > 0x4000 ? 0x4000 : within) };
    j->has_with = *with != 0;
    if (offset(off, &j->off) || (j->has_with && offset(with, &j->with))) { *err = "write the offset in hex, such as 0C"; free(j); return -1; }
    int at = snprintf(j->what, sizeof j->what, "%s [reg+%llX]", words[j->access], (unsigned long long)j->off);
    if (size) at += snprintf(j->what + at, sizeof j->what - (size_t)at, ", %d bytes", size);
    if (j->has_with) snprintf(j->what + at, sizeof j->what - (size_t)at, ", with +%llX%s%s within %X", (unsigned long long)j->with, same ? " of the same register" : "", both ? " in the same way" : "", j->within);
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
