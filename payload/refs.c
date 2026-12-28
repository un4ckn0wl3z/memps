/* A way such as [[[eboot.bin+D6BAAA8]+620]+328]+C was found by numbers that happen to point somewhere. If the
 * game really goes that way, its code has the same steps in it:
 *
 *     mov rax, [eboot.bin+D6BAAA8]
 *     mov rcx, [rax+620]
 *     mov rdx, [rcx+328]
 *     mov eax, [rdx+C]
 *
 * not always in one function, but each step together with the next one somewhere. So a way is taken
 * apart into links: "the static place is used", "it, then +620", "+620, then +328", "+328, then +C". All
 * code is read once, with a note for each register of where its content came from, and every link that
 * is seen gets counted. Missing links prove nothing (compilers put things on the stack, functions hand
 * them on), but a way with all of them is rarely there by chance. */
#include "refs.h"

#include <stdlib.h>
#include <string.h>

#define USED 0x7fffffff /* the link from a static place to nowhere: it is used at all */
#define SPAN 0x1000     /* a static place may be named by the beginning of the structure it is in */

enum { NEAR = 4, FAR = 2 }; /* uses that are kept for each static place: of itself, and of a structure it is in */
typedef struct { uint64_t key; atomic_uint n; } link_t;
typedef struct { uint64_t start; atomic_uint n, far; ref_t at[NEAR], from[FAR]; } start_t;
struct refs { link_t *link; start_t *st; size_t links, starts, nl, ns; uint8_t first[8192], page[8192]; uint64_t lo, hi; };

static uint64_t mix(uint64_t x) { x ^= x >> 31; x *= 0x9e3779b97f4a7c15ull; x ^= x >> 29; x *= 0xbf58476d1ce4e5b9ull; return x ^ x >> 32; }
static uint64_t key_of(int is_static, uint64_t from, int32_t to) { uint64_t k = mix(mix(from + (is_static ? 0x5bd1e995ull << 32 : 0)) + (uint32_t)to); return k ? k : 1; }

refs_t *refs_new(int ways) {
    refs_t *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    for (r->links = 1024; r->links < (size_t)ways * 6 && r->links < 1u << 21;) r->links *= 2;
    for (r->starts = 1024; r->starts < (size_t)ways * 2 && r->starts < 1u << 18;) r->starts *= 2;
    r->link = calloc(r->links, sizeof *r->link);
    r->st = calloc(r->starts, sizeof *r->st);
    r->lo = ~0ull;
    if (r->link && r->st) return r;
    refs_free(r);
    return NULL;
}
void refs_free(refs_t *r) { if (r) { free(r->link); free(r->st); free(r); } }

static link_t *link_at(const refs_t *r, uint64_t key, int make) {
    for (size_t i = key & (r->links - 1);; i = (i + 1) & (r->links - 1)) {
        if (r->link[i].key == key) return &r->link[i];
        if (r->link[i].key) continue;
        if (!make || r->nl >= r->links / 4 * 3) return NULL;
        r->link[i].key = key;
        ((refs_t *)r)->nl++;
        return &r->link[i];
    }
}
static start_t *start_at(const refs_t *r, uint64_t a, int make) {
    for (size_t i = mix(a) & (r->starts - 1);; i = (i + 1) & (r->starts - 1)) {
        if (r->st[i].start == a) return &r->st[i];
        if (r->st[i].start) continue;
        if (!make || r->ns >= r->starts / 4 * 3) return NULL;
        r->st[i].start = a;
        ((refs_t *)r)->ns++;
        return &r->st[i];
    }
}

static void bit(uint8_t *b, uint64_t i) { i &= 65535; b[i >> 3] |= (uint8_t)(1 << (i & 7)); }
static int  is(const uint8_t *b, uint64_t i) { i &= 65535; return b[i >> 3] >> (i & 7) & 1; }

void refs_want(refs_t *r, const refs_way *w) {
    if (!w->start || !start_at(r, w->start, 1)) return;
    bit(r->page, w->start >> 3);
    if (w->start < r->lo) r->lo = w->start;
    if (w->start > r->hi) r->hi = w->start;
    link_at(r, key_of(1, w->start, USED), 1);
    if (w->n) link_at(r, key_of(1, w->start, w->off[0]), 1);
    for (int i = 0; i + 1 < w->n; i++) { bit(r->first, (uint32_t)w->off[i]); link_at(r, key_of(0, (uint32_t)w->off[i], w->off[i + 1]), 1); }
}

int refs_seen(const refs_t *r, const refs_way *w) {
    int n = 0;
    link_t *l = link_at(r, key_of(1, w->start, USED), 0);
    n += l && atomic_load(&l->n);
    if (w->n) { l = link_at(r, key_of(1, w->start, w->off[0]), 0); n += l && atomic_load(&l->n); }
    for (int i = 0; i + 1 < w->n; i++) { l = link_at(r, key_of(0, (uint32_t)w->off[i], w->off[i + 1]), 0); n += l && atomic_load(&l->n); }
    return n;
}

int refs_to(const refs_t *r, uint64_t start, ref_t out[8]) {
    const start_t *s = start_at(r, start, 0);
    int k = 0;
    for (unsigned i = 0; s && i < atomic_load(&s->n) && i < NEAR; i++) out[k++] = s->at[i];
    for (unsigned i = 0; s && i < atomic_load(&s->far) && i < FAR; i++) out[k++] = s->from[i];
    return k;
}

/* ---------- reading the code ---------- */

enum { NOTHING, PLACE, STEP, NAMED }; /* loaded from a static place; loaded from [x+v]; the address v itself */
typedef struct { uint8_t kind; uint64_t v, at; } from_t;
typedef struct { refs_t *r; from_t reg[16]; int any; } me_t;

static int number(ZydisRegister x) { return ZydisRegisterGetClass(x) == ZYDIS_REGCLASS_GPR64 ? ZydisRegisterGetId(x) : -1; }
static void count(refs_t *r, uint64_t key) { link_t *l = link_at(r, key, 0); if (l) atomic_fetch_add(&l->n, 1); }
static start_t *place(refs_t *r, uint64_t a) { return a < r->lo || a > r->hi || !is(r->page, a >> 3) ? NULL : start_at(r, a, 0); }
static void forget(me_t *m, int i) { if (i >= 0 && m->reg[i].kind) { m->reg[i].kind = NOTHING; m->any--; } }
static void note(me_t *m, int i, from_t f) { if (i < 0) return; forget(m, i); m->reg[i] = f; m->any++; }
static void clear(me_t *m) { memset(m->reg, 0, sizeof m->reg); m->any = 0; }

static void one(me_t *m, uint64_t a, const uint8_t *b, size_t n) {
    ZydisDecodedInstruction in;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b, n, &in, op))) return;
    refs_t *r = m->r;
    from_t got = { NOTHING, 0, 0 };
    int into = in.operand_count_visible ? number(op[0].type == ZYDIS_OPERAND_TYPE_REGISTER ? op[0].reg.value : ZYDIS_REGISTER_NONE) : -1;
    for (int k = 0; k < in.operand_count_visible; k++) {
        const ZydisDecodedOperandMem *x = &op[k].mem;
        if (op[k].type != ZYDIS_OPERAND_TYPE_MEMORY) continue;
        int64_t d = x->disp.has_displacement ? x->disp.value : 0;
        int base = number(x->base), rip = x->base == ZYDIS_REGISTER_RIP, load = in.mnemonic == ZYDIS_MNEMONIC_MOV && k == 1 && into >= 0;
        uint64_t named = rip ? a + in.length + (uint64_t)d : 0;
        if (x->type == ZYDIS_MEMOP_TYPE_AGEN) {
            if (rip && in.mnemonic == ZYDIS_MNEMONIC_LEA && named <= r->hi && named + SPAN > r->lo) got = (from_t){ NAMED, named, a };
            start_t *s = rip ? place(r, named) : NULL; /* often it only hands the address on to a function */
            if (s) {
                unsigned i = in.mnemonic == ZYDIS_MNEMONIC_LEA ? atomic_fetch_add(&s->n, 1) : NEAR;
                if (i < NEAR) s->at[i] = (ref_t){ a, 0 };
                count(r, key_of(1, named, USED));
            }
            break;
        }
        if (x->type != ZYDIS_MEMOP_TYPE_MEM) break;
        uint64_t at = a;
        int32_t add = 0;
        if (base >= 0 && m->reg[base].kind == NAMED && x->index == ZYDIS_REGISTER_NONE && d >= 0 && d < SPAN) { named = m->reg[base].v + (uint64_t)d; at = m->reg[base].at; add = (int32_t)d; }
        start_t *s = named ? place(r, named) : NULL;
        if (s && at != a && !add) { count(r, key_of(1, named, USED)); if (load) got = (from_t){ PLACE, named, a }; break; } /* the lea is noted already */
        if (s) {
            unsigned i = add ? atomic_fetch_add(&s->far, 1) : atomic_fetch_add(&s->n, 1);
            if (i < (add ? FAR : NEAR)) (add ? s->from : s->at)[i] = (ref_t){ at, add };
            count(r, key_of(1, named, USED));
            if (load) got = (from_t){ PLACE, named, a };
            break;
        }
        if (base < 0 || base == 4 || base == 5) break; /* rsp and rbp: the function's own variables */
        if (m->reg[base].kind == PLACE) count(r, key_of(1, m->reg[base].v, (int32_t)d));
        else if (m->reg[base].kind == STEP) count(r, key_of(0, m->reg[base].v, (int32_t)d));
        if (load && d >= INT32_MIN && d <= INT32_MAX && is(r->first, (uint32_t)(int32_t)d)) got = (from_t){ STEP, (uint32_t)(int32_t)d, a };
        break;
    }
    if (in.mnemonic == ZYDIS_MNEMONIC_MOV && into >= 0 && in.operand_count_visible == 2 && op[1].type == ZYDIS_OPERAND_TYPE_REGISTER) { int from = number(op[1].reg.value); if (from >= 0) got = m->reg[from]; }
    if (m->any) for (int k = 0; k < in.operand_count; k++) if (op[k].type == ZYDIS_OPERAND_TYPE_REGISTER && op[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) forget(m, number(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, op[k].reg.value)));
    if (got.kind) note(m, into, got);
    if (m->any) switch (in.meta.category) {
        case ZYDIS_CATEGORY_RET: case ZYDIS_CATEGORY_UNCOND_BR: clear(m); break;
        case ZYDIS_CATEGORY_CALL: { static const uint8_t lost[] = { 0, 1, 2, 6, 7, 8, 9, 10, 11 }; for (size_t i = 0; i < sizeof lost; i++) forget(m, lost[i]); } break;
        default: break;
    }
}

static void window(void *me, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *carry, uint64_t first) {
    me_t *m = me;
    size_t i = *carry;
    const refs_t *r = m->r;
    while (i < own) {
        ZydisDecodedInstruction in;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b + i, n - i, &in))) { i++; clear(m); continue; }
        /* The full decoding is slow, so only when something can come of it. */
        int look = m->any > 0;
        if (!look && in.attributes & ZYDIS_ATTRIB_HAS_MODRM && in.raw.modrm.mod != 3) {
            if (in.raw.modrm.mod == 0 && in.raw.modrm.rm == 5) { uint64_t t = a + i + in.length + (uint64_t)in.raw.disp.value; look = t <= r->hi && t + SPAN > r->lo; }
            else look = in.mnemonic == ZYDIS_MNEMONIC_MOV && is(r->first, (uint32_t)(int32_t)(in.raw.disp.size ? in.raw.disp.value : 0));
        }
        if (look && a + i >= first) one(m, a + i, b + i, n - i);
        i += in.length;
    }
    *carry = i - own;
}

const char *refs_look(refs_t *r, int pid, atomic_int *stop, atomic_ullong *done, atomic_ullong *total) {
    me_t m[SWEEPERS];
    void *me[SWEEPERS];
    memset(m, 0, sizeof m);
    for (int i = 0; i < SWEEPERS; i++) { m[i].r = r; me[i] = &m[i]; }
    return code_sweep(pid, 1, window, me, stop, done, total);
}
