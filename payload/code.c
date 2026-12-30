/* The game's code, as instructions. Only read, and only with the system's debug call: when the
 * hypervisor guards the code, that answers with an error and nothing else happens. The decoding is
 * done by Zydis. */
#include "app.h"
#include "code.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ROWS_MAX 200
#define ROW_LEN  420

/* The parts of the game's own modules that can run, sorted by address. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static map_t *areas;
static int    count, of;
static time_t when;

/* With the lock held. */
static void look(int pid) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (areas && of == pid && now.tv_sec - when < 5) return;
    int all = 0, nmods = 0;
    map_t *m = sys_maps(pid, &all);
    mod_t *mods = mod_list(pid, &nmods);
    free(areas);
    areas = calloc((size_t)all + 1, sizeof *areas);
    count = 0;
    of = pid;
    when = now.tv_sec;
    for (int i = 0; m && mods && areas && i < all; i++) {
        const mod_t *in = m[i].prot & MAP_X ? mod_in(mods, nmods, m[i].start) : NULL;
        if (!in || in->system || mem_system_page(m[i].start, m[i].end)) continue;
        if (count && areas[count - 1].end == m[i].start) areas[count - 1].end = m[i].end;
        else areas[count++] = m[i];
    }
    free(m);
    free(mods);
}

map_t *code_areas(int pid, int *n) {
    pthread_mutex_lock(&lock);
    look(pid);
    map_t *out = malloc(((size_t)count + 1) * sizeof *out);
    if (out && count) memcpy(out, areas, (size_t)count * sizeof *out);
    *n = out ? count : 0;
    pthread_mutex_unlock(&lock);
    return out;
}

/* The area a is in; a == 0: the first one of eboot.bin. */
static int area_of(int pid, uint64_t a, map_t *out) {
    uint64_t base = a ? 0 : mod_base(pid, "eboot.bin");
    int found = 0;
    pthread_mutex_lock(&lock);
    look(pid);
    for (int i = 0; i < count && !found; i++) if (a ? a >= areas[i].start && a < areas[i].end : areas[i].end > base) { *out = areas[i]; found = 1; }
    pthread_mutex_unlock(&lock);
    return found;
}

ZydisDecoder          decoder;
static ZydisFormatter formatter;
static void once(void) {
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    ZydisFormatterInit(&formatter, ZYDIS_FORMATTER_STYLE_INTEL);
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_HEX_PREFIX, (ZyanUPointer)"");
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_ADDR_PADDING_ABSOLUTE, ZYDIS_PADDING_DISABLED);
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_DISP_PADDING, ZYDIS_PADDING_DISABLED);
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_IMM_PADDING, ZYDIS_PADDING_DISABLED);
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_IMM_SIGNEDNESS, ZYDIS_SIGNEDNESS_SIGNED); /* -8, not FFFFFFFFFFFFFFF8 */
}
void code_ready(void) { static pthread_once_t ready = PTHREAD_ONCE_INIT; pthread_once(&ready, once); }

static int length_at(const uint8_t *b, size_t n) {
    ZydisDecodedInstruction in;
    return ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b, n, &in)) ? in.length : 1;
}

/* Instructions have no marks where they begin. So decoding starts some way before and is taken when it
 * arrives at `end` exactly; it falls into step by itself after a few. Returns where the last `rows` begin. */
static size_t step_back(const uint8_t *b, size_t end, int rows) {
    for (size_t from = 0; from < 32 && from < end; from++) {
        size_t last[ROWS_MAX], at = from;
        int n = 0;
        while (at < end) { last[n++ % rows] = at; at += (size_t)length_at(b + at, end + 15 - at); }
        if (at == end) return n > rows ? last[n % rows] : last[0];
    }
    return end > (size_t)rows ? end - (size_t)rows : 0;
}

/* One instruction as a JSON object, at most ROW_LEN long. *n: its bytes. 0 when b ends in the middle of it. */
static int row_json(int pid, uint64_t here, const uint8_t *b, size_t have, int cut, char *out, int *n) {
    ZydisDecodedInstruction ins;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    uint64_t target = 0;
    char text[160], hex[32], s[72], to[72] = "";
    const char *kind = "";
    int data = 0;
    *n = 1;
    if (ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b, have, &ins, op)) && ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&formatter, &ins, op, ins.operand_count_visible, text, sizeof text, here, NULL))) {
        *n = ins.length;
        kind = ins.meta.category == ZYDIS_CATEGORY_CALL ? "call" : ins.meta.category == ZYDIS_CATEGORY_UNCOND_BR ? "jmp" : ins.meta.category == ZYDIS_CATEGORY_COND_BR ? "jcc" : ins.meta.category == ZYDIS_CATEGORY_RET ? "ret" : "";
        for (int k = 0; k < ins.operand_count_visible && !target; k++) {
            ZyanU64 t;
            int rel = op[k].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op[k].imm.is_relative, rip = op[k].type == ZYDIS_OPERAND_TYPE_MEMORY && op[k].mem.base == ZYDIS_REGISTER_RIP;
            if ((rel || rip) && ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&ins, &op[k], here, &t))) { target = t; data = rip; }
        }
    } else {
        if (cut && have < 15) return 0;
        snprintf(text, sizeof text, "db %02X", b[0]);
        kind = "bad";
    }
    for (int k = 0; k < *n; k++) sprintf(hex + k * 2, "%02x", b[k]);
    mod_text(pid, here, s, sizeof s);
    if (target) mod_text(pid, target, to, sizeof to);
    int at = sprintf(out, "{\"a\":\"%llx\",\"s\":\"%s\",\"b\":\"%s\",\"t\":\"%s\",\"k\":\"%s\"", (unsigned long long)here, s, hex, text, kind);
    if (target) at += sprintf(out + at, ",\"to\":\"%llx\",\"ts\":\"%s\",\"d\":%s", (unsigned long long)target, to, !data ? "\"code\"" : mem_ok(pid, target, 8, 0) ? "\"data\"" : "\"\"");
    out[at++] = '}';
    out[at] = 0;
    return at;
}

/* Instructions at places from all over, as after a search. */
char *code_rows(int pid, const uint64_t *a, int n, size_t *len) {
    char *out = malloc((size_t)n * (ROW_LEN + 2) + 8);
    size_t at = 0;
    code_ready();
    if (!out) return NULL;
    out[at++] = '[';
    for (int i = 0; i < n; i++) {
        uint8_t b[16] = { 0 };
        int l;
        size_t got = sys_read(pid, a[i], b, 15);
        if (i) out[at++] = ',';
        at += (size_t)row_json(pid, a[i], b, got ? got : 1, 0, out + at, &l);
    }
    out[at++] = ']';
    out[at] = 0;
    *len = at;
    return out;
}

/* `rows` instructions from a on, or those before it. a == 0: where the code of eboot.bin begins. */
char *code_json(int pid, uint64_t a, int rows, int before, size_t *len, const char **err) {
    code_ready();
    map_t in;
    if (rows < 1 || rows > ROWS_MAX) rows = 40;
    if (!area_of(pid, a, &in)) { *err = a ? "there is no code of the game at this address" : "the game's code wasn't found yet"; return NULL; }
    if (!a) a = in.start;
    size_t back = before ? (size_t)rows * 15 + 64 : 0;
    if (a - in.start < back) back = a - in.start;
    size_t want = back + (before ? 16 : (size_t)rows * 15);
    if (in.end - (a - back) < want) want = in.end - (a - back);
    uint8_t *b = calloc(1, want + 32);
    char *out = malloc((size_t)rows * (ROW_LEN + 2) + 300);
    size_t got = b ? sys_read(pid, a - back, b, want) : 0, at = 0;
    if (!out || got <= back) { free(b); free(out); *err = got || !b || !out ? "this can't be read just now" : "the code can't be read: the console guards it"; return NULL; }
    size_t p = back ? step_back(b, back, rows) : 0, end = before ? back : got;
    at += (size_t)sprintf(out, "{\"start\":\"%llx\",\"end\":\"%llx\",\"rows\":[", (unsigned long long)in.start, (unsigned long long)in.end);
    for (int i = 0; i < rows && p < end; i++) {
        int n, k;
        if (i) out[at++] = ',';
        if (!(k = row_json(pid, a - back + p, b + p, got - p, got < want, out + at, &n))) { if (i) at--; break; }
        at += (size_t)k;
        p += (size_t)n;
    }
    at += (size_t)sprintf(out + at, "],\"next\":\"%llx\"}", (unsigned long long)(a - back + p));
    free(b);
    *len = at;
    return out;
}

int code_in(int pid, uint64_t a) { map_t m; return a && area_of(pid, a, &m); }

int code_length(const uint8_t *b, size_t n) {
    ZydisDecodedInstruction in;
    code_ready();
    return ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b, n, &in)) ? in.length : 0;
}

int code_text(uint64_t a, const uint8_t *b, size_t n, char *out, size_t cap) {
    size_t at = 0, p = 0;
    *out = 0;
    code_ready();
    for (int same = 0; p < n && at + 60 < cap;) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        char t[160];
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b + p, n - p, &in, op)) || !ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&formatter, &in, op, in.operand_count_visible, t, sizeof t, a + p, NULL))) { snprintf(t, sizeof t, "db %02X", b[p]); in.length = 1; }
        int nop = in.length == 1 && b[p] == 0x90;
        p += in.length;
        if (nop && same++) continue; /* one nop stands for all in a row */
        if (!nop) same = 0;
        at += (size_t)snprintf(out + at, cap - at, "%s%.58s", at ? "; " : "", t);
    }
    return (int)at;
}

uint64_t code_first(int pid, const uint8_t *want, int len) {
    int n = 0;
    map_t *m = code_areas(pid, &n);
    uint8_t *b = malloc(1 << 20), *ok = malloc((1 << 20) / 4096 + 2);
    uint64_t at = 0;
    for (int i = 0; b && ok && i < n && !at; i++)
        for (uint64_t a = m[i].start; a < m[i].end && !at; a += (1 << 20) - 32) {
            size_t k = m[i].end - a < 1 << 20 ? (size_t)(m[i].end - a) : 1 << 20;
            if (!mem_read(pid, a, b, k, ok)) continue;
            for (size_t p = 0; p + (size_t)len <= k && !at; p++) if (b[p] == want[0] && !memcmp(b + p, want, (size_t)len)) at = a + p;
        }
    free(m);
    free(b);
    free(ok);
    return at;
}

/* ---------- all of it ---------- */

#define SWIN   (1u << 20)
#define MARGIN 256 /* decoded before a part begins, to fall into step */
typedef struct { int pid, steps; sweep_fn fn; void *me; const map_t *m; int maps; uint64_t from, to; atomic_int *stop; atomic_ullong *done; } sweep_t; /* from, to: counted over all areas */

static void *sweep_part(void *arg) {
    const sweep_t *p = arg;
    uint8_t *b = calloc(1, SWIN + 80), *ok = malloc(SWIN / 4096 + 4);
    uint64_t before = 0;
    for (int i = 0; b && ok && i < p->maps; before += p->m[i].end - p->m[i].start, i++) {
        uint64_t size = p->m[i].end - p->m[i].start;
        if (p->to <= before || p->from >= before + size) continue;
        uint64_t a = p->m[i].start + (p->from > before ? p->from - before : 0), z = p->to < before + size ? p->m[i].start + (p->to - before) : p->m[i].end, first = a;
        size_t carry = 0;
        if (p->steps && a - p->m[i].start >= MARGIN) a -= MARGIN;
        for (; a < z; a += SWIN) {
            if (atomic_load(p->stop)) goto out;
            size_t own = z - a < SWIN ? (size_t)(z - a) : SWIN, n = p->m[i].end - a < own + 64 ? (size_t)(p->m[i].end - a) : own + 64;
            if (!mem_read(p->pid, a, b, n, ok) && !sys_alive(p->pid)) goto out;
            p->fn(p->me, a, b, n, own, &carry, first);
            atomic_fetch_add(p->done, own);
        }
    }
out:
    free(b);
    free(ok);
    return NULL;
}

const char *code_sweep(int pid, int steps, sweep_fn fn, void *me[SWEEPERS], atomic_int *stop, atomic_ullong *done, atomic_ullong *total) {
    int maps = 0, on[SWEEPERS];
    map_t *m = code_areas(pid, &maps);
    sweep_t p[SWEEPERS];
    pthread_t t[SWEEPERS];
    uint64_t sum = 0;
    code_ready();
    for (int i = 0; i < maps; i++) sum += m[i].end - m[i].start;
    atomic_store(done, 0);
    atomic_store(total, sum);
    if (!sum) { free(m); return "the game's code wasn't found"; }
    for (int i = 0; i < SWEEPERS; i++) {
        p[i] = (sweep_t){ pid, steps, fn, me[i], m, maps, sum / SWEEPERS * (uint64_t)i, i == SWEEPERS - 1 ? sum : sum / SWEEPERS * (uint64_t)(i + 1), stop, done };
        if (!(on[i] = pthread_create(&t[i], NULL, sweep_part, &p[i]) == 0)) sweep_part(&p[i]);
    }
    for (int i = 0; i < SWEEPERS; i++) if (on[i]) pthread_join(t[i], NULL);
    free(m);
    return atomic_load(stop) ? "stopped" : !sys_alive(pid) ? "the game is gone" : NULL;
}

int code_readable(int pid) {
    map_t m;
    uint8_t b;
    return area_of(pid, 0, &m) && sys_read(pid, m.start, &b, 1) == 1;
}

/* The game may be running through this very place. Eight bytes at a multiple of eight get there in one go,
 * so if the change fits into such eight, it is written together with what stands around it. */
int code_put(int pid, uint64_t a, const uint8_t *b, int len) {
    uint8_t w[8];
    uint64_t at = a & ~7ull;
    if (a + (uint64_t)len <= at + 8 && code_in(pid, at) && sys_read(pid, at, w, 8) == 8) {
        memcpy(w + (a - at), b, (size_t)len);
        return sys_write_fixed(pid, at, w, 8) == 8 ? 0 : -1;
    }
    return sys_write_fixed(pid, a, b, (size_t)len) == (size_t)len ? 0 : -1;
}
