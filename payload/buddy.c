/* From a value to the functions that change it, by rule and without guessing.
 *
 * It is what a person does by hand. The value has a way: a static place, and from there over pointers. The game
 * goes such ways itself. So:
 *
 *   1. All code is read once: where functions begin, who calls whom, and who uses the static place.
 *   2. The functions that use it are read closely. For each register is noted what it holds: the pointer after
 *      so many steps of the way and how far from it, a number and which argument it came from, or nothing known.
 *      A list of objects counts, too: a pointer plus a number times their size stays that pointer, and the size
 *      is read from the game when the code does so.
 *   3. When such a pointer is handed to another function, that one is read as well, now knowing its argument; when
 *      it is given back, all that call this one are. So the object is followed through the game, and no other
 *      object with a field at the same distance gets in.
 *   4. Those that write the value, and those from which one gets there with the same object, are the answer. In
 *      front are the ones that are told by how much.
 *
 * Not seen: calls over tables of functions, and what goes through memory. Branches are read in the order in which
 * they stand. Only reading. */
#include "buddy.h"

#include <stdlib.h>
#include <string.h>

static int grow(void **v, uint32_t n, uint32_t *cap, size_t each) {
    if (n < *cap) return 1;
    uint32_t c = *cap ? *cap * 2 : 4096;
    void *w = realloc(*v, c * each);
    if (!w) return 0;
    *v = w;
    *cap = c;
    return 1;
}

/* ---------- 1. the map ---------- */

typedef struct { uint64_t from, to; } call_t;
struct buddy_part {
    uint64_t start[32]; int nstart; int32_t via[32];
    uint64_t end; int in;
    uint64_t *f; uint32_t nf, cf;
    call_t   *c; uint32_t nc, cc;
    call_t   *u; uint32_t nu, cu; /* uses of a static place, and reads of a pointer at one of the distances in via */
    int full;
};
struct buddy_map { uint64_t *f; uint32_t nf; call_t *c; uint32_t nc; call_t *u; uint32_t nu; };

buddy_part_t *buddy_part(const uint64_t *starts, const int32_t *via, int n) {
    buddy_part_t *p = calloc(1, sizeof *p);
    for (int i = 0; p && i < n && i < 32; i++) { p->via[p->nstart] = via[i]; p->start[p->nstart++] = starts[i]; }
    return p;
}
void buddy_free(buddy_part_t *p) { if (p) { free(p->f); free(p->c); free(p->u); } free(p); }

/* A function ends behind a ret or a jump, when nothing before it jumps further. */
void buddy_window(buddy_part_t *p, uint64_t a, const uint8_t *b, size_t n, size_t own, size_t *carry, uint64_t first) {
    size_t i = *carry;
    while (i < own) {
        ZydisDecodedInstruction in;
        uint64_t at = a + i;
        if (b[i] == 0xcc || !ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b + i, n - i, &in))) { p->in = 0; i++; continue; }
        const int cat = in.meta.category, jump = cat == ZYDIS_CATEGORY_UNCOND_BR || cat == ZYDIS_CATEGORY_COND_BR;
        if (!p->in && in.mnemonic != ZYDIS_MNEMONIC_NOP) {
            p->in = 1;
            p->end = at;
            if (at >= first) { if (grow((void **)&p->f, p->nf, &p->cf, sizeof *p->f)) p->f[p->nf++] = at; else p->full = 1; }
        }
        if ((cat == ZYDIS_CATEGORY_CALL || jump) && in.raw.imm[0].is_relative) {
            uint64_t to = at + in.length + (uint64_t)in.raw.imm[0].value.s;
            if (jump && to > p->end && to < at + 0x4000 && in.raw.imm[0].size <= 32 && (cat == ZYDIS_CATEGORY_COND_BR || (to & 15) || to < at + 0x400)) p->end = to;
            if ((cat == ZYDIS_CATEGORY_CALL || cat == ZYDIS_CATEGORY_UNCOND_BR) && at >= first && in.raw.imm[0].size == 32) { if (grow((void **)&p->c, p->nc, &p->cc, sizeof *p->c)) p->c[p->nc++] = (call_t){ at, to }; else p->full = 1; }
        }
        if (at >= first && in.attributes & ZYDIS_ATTRIB_HAS_MODRM && in.raw.modrm.mod == 0 && in.raw.modrm.rm == 5) {
            uint64_t to = at + in.length + (uint64_t)in.raw.disp.value;
            for (int k = 0; k < p->nstart; k++) if (to == p->start[k]) { if (grow((void **)&p->u, p->nu, &p->cu, sizeof *p->u)) p->u[p->nu++] = (call_t){ at, to }; else p->full = 1; }
        }
        else if (at >= first && in.mnemonic == ZYDIS_MNEMONIC_MOV && in.opcode == 0x8b && in.operand_width == 64 && in.raw.modrm.mod != 3 && in.raw.disp.size && in.raw.disp.value >= 0x20)
            for (int k = 0; k < p->nstart; k++) if (in.raw.disp.value == p->via[k]) { if (grow((void **)&p->u, p->nu, &p->cu, sizeof *p->u)) p->u[p->nu++] = (call_t){ at, (uint64_t)in.raw.disp.value }; else p->full = 1; break; }
        if ((cat == ZYDIS_CATEGORY_RET || cat == ZYDIS_CATEGORY_UNCOND_BR || in.mnemonic == ZYDIS_MNEMONIC_UD2) && at + in.length > p->end) p->in = 0;
        i += in.length;
    }
    *carry = i - own;
}

static int by_u64(const void *x, const void *y) { uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y; return a < b ? -1 : a > b; }
static int by_to(const void *x, const void *y) { const call_t *a = x, *b = y; return a->to != b->to ? (a->to < b->to ? -1 : 1) : a->from < b->from ? -1 : a->from > b->from; }

buddy_map_t *buddy_map(buddy_part_t *const *p, int parts) {
    buddy_map_t *m = calloc(1, sizeof *m);
    uint32_t nf = 0, nc = 0, nu = 0;
    int full = 0;
    for (int i = 0; i < parts; i++) { nf += p[i]->nf; nc += p[i]->nc; nu += p[i]->nu; full |= p[i]->full; }
    if (!m) return NULL;
    m->f = malloc((nf + 1) * sizeof *m->f);
    m->c = malloc((nc + 1) * sizeof *m->c);
    m->u = malloc((nu + 1) * sizeof *m->u);
    if (full || !m->f || !m->c || !m->u) { buddy_map_free(m); return NULL; }
    for (int i = 0; i < parts; i++) {
        if (p[i]->nf) memcpy(m->f + m->nf, p[i]->f, p[i]->nf * sizeof *m->f);
        if (p[i]->nc) memcpy(m->c + m->nc, p[i]->c, p[i]->nc * sizeof *m->c);
        if (p[i]->nu) memcpy(m->u + m->nu, p[i]->u, p[i]->nu * sizeof *m->u);
        m->nf += p[i]->nf; m->nc += p[i]->nc; m->nu += p[i]->nu;
        free(p[i]->f); free(p[i]->c); free(p[i]->u);
        p[i]->f = NULL; p[i]->c = p[i]->u = NULL;
        p[i]->nf = p[i]->nc = p[i]->nu = p[i]->cf = p[i]->cc = p[i]->cu = 0;
    }
    qsort(m->f, m->nf, sizeof *m->f, by_u64);
    qsort(m->c, m->nc, sizeof *m->c, by_to);
    return m;
}
void buddy_map_free(buddy_map_t *m) { if (m) { free(m->f); free(m->c); free(m->u); } free(m); }
uint32_t buddy_functions(const buddy_map_t *m) { return m->nf; }

/* The last function that begins at a or before it: its number, or -1. */
static int function_of(const buddy_map_t *m, uint64_t a) {
    uint32_t lo = 0, hi = m->nf;
    while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (m->f[mid] <= a) lo = mid + 1; else hi = mid; }
    return (int)lo - 1;
}

/* ---------- 2. following the object ---------- */

enum { SUM = 1, LESS = 2, LIMIT = 4, SELF = 8, FIXED = 16 };
/* t: 0 nothing known; 1 the static place itself, 2 the pointer read from it, and so on: "pointer number t - 1".
 * d: how far from it; step: plus some number of these. For numbers: from which argument, and which field. */
typedef struct { uint8_t t, fl; uint8_t ft; uint16_t arg; int32_t d, step, of; } held_t;
#define LAST(w) ((w)->n + 1) /* the pointer to the object with the value */

#define GIVES 12
typedef struct { uint64_t to; uint32_t at; uint16_t slot[10]; } give_t; /* a call with one of the pointers; which own arguments the numbers in its arguments come from */
typedef struct {
    uint64_t f;
    held_t   in[6], out;   /* what is known of its arguments; what it gives back */
    uint8_t  todo, again, writes, wfl, part, guess;
    uint32_t wat;
    uint16_t amount, uses, zero;
    int      ngive; give_t *give;
    int      next, level, callers; uint32_t nat;
} node_t;

typedef struct {
    const buddy_map_t *m; const buddy_way_t *w; buddy_read_fn read; void *me;
    node_t  *n; uint32_t nn, cn;
    int32_t *hash; uint32_t size;
    /* the function that is being read */
    held_t   r[16], x[16], s[64]; int32_t sat[64]; int ns, lost, me_n, alone;
} look_t;

static int node_of(look_t *l, uint64_t f, int make) {
    uint32_t h = (uint32_t)(f * 0x9e3779b97f4a7c15ull >> 40) & (l->size - 1);
    while (l->hash[h] >= 0) { if (l->n[l->hash[h]].f == f) return l->hash[h]; h = (h + 1) & (l->size - 1); }
    if (!make || l->nn >= l->size / 2 || !grow((void **)&l->n, l->nn, &l->cn, sizeof *l->n)) return -1;
    memset(&l->n[l->nn], 0, sizeof *l->n);
    l->n[l->nn].f = f;
    l->n[l->nn].next = -1;
    return l->hash[h] = (int32_t)l->nn++;
}

static held_t *slot(look_t *l, int32_t d, int make) {
    for (int i = 0; i < l->ns; i++) if (l->sat[i] == d) return &l->s[i];
    if (!make) return NULL;
    int i = l->ns < 64 ? l->ns++ : (l->lost = (l->lost + 1) & 63);
    l->sat[i] = d;
    return &l->s[i];
}
static int gpr(ZydisRegister r) {
    r = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, r);
    return ZydisRegisterGetClass(r) == ZYDIS_REGCLASS_GPR64 ? ZydisRegisterGetId(r) : -1;
}
static int vec(ZydisRegister r) { ZydisRegisterClass c = ZydisRegisterGetClass(r); int i = ZydisRegisterGetId(r); return (c == ZYDIS_REGCLASS_XMM || c == ZYDIS_REGCLASS_YMM) && i < 16 ? i : -1; }
static held_t *reg_of(look_t *l, const ZydisDecodedOperand *o) {
    if (o->type != ZYDIS_OPERAND_TYPE_REGISTER) return NULL;
    int i = gpr(o->reg.value);
    if (i >= 0) return &l->r[i];
    return (i = vec(o->reg.value)) >= 0 ? &l->x[i] : NULL;
}

/* Does a place at d, or some number of steps further, lie at off? */
static int meets(int32_t d, int32_t step, int32_t off) { return d == off || (step >= 16 && (off - d) % step == 0); }
static int32_t gcd(int32_t a, int32_t b) { while (b) { int32_t c = a % b; a = b; b = c; } return a < 0 ? -a : a; }
/* An unknown number: a multiple of what? */
static int32_t times(const held_t *h) { return h->step ? h->step : h->fl & FIXED && !h->arg ? 0 : 1; }

/* Where an operand in memory lies; t 0: unknown. */
static held_t where(look_t *l, const ZydisDecodedOperand *o, uint64_t next) {
    const ZydisDecodedOperandMem *m = &o->mem;
    held_t v = { 0 };
    int64_t d = m->disp.has_displacement ? m->disp.value : 0;
    if (m->type != ZYDIS_MEMOP_TYPE_MEM && m->type != ZYDIS_MEMOP_TYPE_AGEN) return v;
    if (m->base == ZYDIS_REGISTER_RIP) {
        int64_t far = (int64_t)(next + (uint64_t)d - l->w->start);
        if (far > -0x1000 && far < 0x1000) { v.t = 1; v.d = (int32_t)far; }
        return v;
    }
    int b = gpr(m->base), x = gpr(m->index), scale = m->scale ? m->scale : 1;
    if (b < 0 || b == 4 || b == 5) return v;
    held_t h = l->r[b], k = x >= 0 ? l->r[x] : (held_t){ 0 };
    if (!h.t && x >= 0 && scale == 1 && k.t) { held_t c = h; h = k; k = c; }
    if (!h.t) return v;
    v.t = h.t;
    v.d = h.d + (int32_t)d;
    v.step = h.step;
    if (x >= 0) v.step = gcd(v.step, times(&k) * scale);
    if (x >= 0 && !v.step) v.step = 1;
    return v;
}

static held_t both(held_t a, held_t b) { /* a number made from two */
    held_t v = a;
    v.arg |= b.arg;
    v.fl |= b.fl;
    if (!(a.fl & FIXED) || !(b.fl & FIXED)) v.fl &= (uint8_t)~FIXED;
    if (!v.ft) { v.ft = b.ft; v.of = b.of; }
    v.t = 0;
    v.d = v.step = 0;
    return v;
}

static void know(look_t *l, uint64_t f, int arg, const held_t *h) { /* arg 6: what it gives back is known, so all that call it are to be read */
    if (l->alone) return;
    if (arg < 6) {
        int i = node_of(l, f, 1);
        if (i < 0 || l->n[i].in[arg].t) return;
        l->n[i].in[arg] = (held_t){ .t = h->t, .d = h->d, .step = h->step };
        l->n[i].todo = 1;
        return;
    }
    call_t *c = l->m->c;
    uint32_t lo = 0, hi = l->m->nc;
    while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (c[mid].to < f) lo = mid + 1; else hi = mid; }
    for (int k = 0; lo < l->m->nc && c[lo].to == f && k < 20000; lo++, k++) {
        int in = function_of(l->m, c[lo].from), i = in < 0 ? -1 : node_of(l, l->m->f[in], 1);
        if (i >= 0) l->n[i].todo = 1;
    }
}

static void leaves(look_t *l, node_t *me, uint64_t a, uint64_t to, int back) {
    static const uint8_t args[6] = { 7, 6, 2, 1, 8, 9 };
    int typed = 0;
    for (int i = 0; i < 6; i++) typed |= l->r[args[i]].t > 1;
    if (typed && !l->alone) {
        for (int i = 0; i < 6; i++) if (l->r[args[i]].t > 1) know(l, to, i, &l->r[args[i]]);
        me = &l->n[l->me_n];
        if (!me->give) me->give = calloc(GIVES, sizeof *me->give);
        int k = 0;
        while (k < me->ngive && !(me->give[k].to == to && me->give[k].at == (uint32_t)(a - me->f))) k++;
        if (me->give && k < GIVES) {
            give_t *g = &me->give[k];
            if (k == me->ngive) me->ngive++;
            g->to = to;
            g->at = (uint32_t)(a - me->f);
            for (int i = 0; i < 4; i++) g->slot[i] = l->x[i].arg;
            for (int i = 0; i < 6; i++) g->slot[4 + i] = l->r[args[i]].t ? 0 : l->r[args[i]].arg;
        }
    }
    int c = node_of(l, to, 0);
    held_t v = c >= 0 && l->n[c].out.t ? l->n[c].out : (held_t){ .arg = l->x[0].arg };
    if (back) { /* a jump in place of the last call */
        if (v.t > 1 && !me->out.t) { me->out = v; know(l, me->f, 6, NULL); }
        return;
    }
    static const uint8_t lost[] = { 0, 1, 2, 6, 7, 8, 9, 10, 11 };
    held_t f = { .arg = l->x[0].arg };
    for (size_t i = 0; i < sizeof lost; i++) l->r[lost[i]] = (held_t){ 0 };
    memset(l->x, 0, sizeof l->x);
    if (v.t) l->r[0] = v;
    l->x[0] = f;
}

static held_t read_from(look_t *l, held_t p, const ZydisDecodedOperand *o) {
    held_t v = { 0 };
    if (!p.t) return v;
    v.ft = p.t;
    v.of = p.d;
    v.step = p.step;
    int k = p.t - 1; /* steps gone so far */
    if (o->size == 64 && k <= l->w->n && k < l->w->n + 0) { if (meets(p.d, p.step, k ? l->w->off[k - 1] : 0)) v = (held_t){ .t = (uint8_t)(p.t + 1) }; }
    if (!v.t) v.step = 0;
    return v;
}

static void one(look_t *l, uint64_t a, const ZydisDecodedInstruction *in, const ZydisDecodedOperand *op) {
    node_t *me = &l->n[l->me_n];
    const int n = in->operand_count_visible, cat = in->meta.category;
    const ZydisMnemonic m = in->mnemonic;
    const uint64_t next = a + in->length;
    if (cat == ZYDIS_CATEGORY_RET) { if (l->r[0].t > 1 && !me->out.t) { me->out = (held_t){ .t = l->r[0].t, .d = l->r[0].d, .step = l->r[0].step }; know(l, me->f, 6, NULL); } return; }
    if (cat == ZYDIS_CATEGORY_CALL) { leaves(l, me, a, in->raw.imm[0].is_relative ? next + (uint64_t)in->raw.imm[0].value.s : 0, 0); return; }
    if (cat == ZYDIS_CATEGORY_COND_BR || !n) return;
    held_t *to = reg_of(l, &op[0]), v[5] = { { 0 } };
    const int flt = (to && to >= l->x && to < l->x + 16) || (n > 1 && op[n - 1].type == ZYDIS_OPERAND_TYPE_REGISTER && vec(op[n - 1].reg.value) >= 0);
    for (int k = 0; k < n && k < 5; k++) {
        if (!(op[k].actions & ZYDIS_OPERAND_ACTION_MASK_READ) && cat != ZYDIS_CATEGORY_CMOV) continue;
        if (op[k].type == ZYDIS_OPERAND_TYPE_REGISTER) { held_t *r = reg_of(l, &op[k]); if (r) { v[k] = *r; if (cat != ZYDIS_CATEGORY_PUSH) me->uses |= r->arg; } }
        else if (op[k].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) v[k].fl = FIXED;
        else if (op[k].type == ZYDIS_OPERAND_TYPE_MEMORY && op[k].mem.type == ZYDIS_MEMOP_TYPE_MEM) {
            int b = gpr(op[k].mem.base);
            held_t *s;
            if (b == 5 || b == 4) { if (op[k].mem.index == ZYDIS_REGISTER_NONE && (s = slot(l, (int32_t)op[k].mem.disp.value, 0))) v[k] = *s; }
            else v[k] = read_from(l, where(l, &op[k], next), &op[k]);
        }
    }
    held_t res = { 0 };
    switch (m) {
    case ZYDIS_MNEMONIC_LEA:
        res = where(l, &op[1], next);
        if (!res.t) {
            int b = gpr(op[1].mem.base), x = gpr(op[1].mem.index);
            if (op[1].mem.base == ZYDIS_REGISTER_RIP || b == 4 || b == 5) break;
            held_t p = b >= 0 ? l->r[b] : (held_t){ .fl = FIXED }, q = x >= 0 ? l->r[x] : (held_t){ .fl = FIXED };
            int32_t step = gcd(b >= 0 ? times(&p) : 0, x >= 0 ? times(&q) * op[1].mem.scale : 0);
            if (b >= 0 && b == x && step >= 1) step = times(&p) * (1 + op[1].mem.scale);
            res = both(p, q);
            res.step = step;
            if (op[1].mem.disp.has_displacement && op[1].mem.disp.value) { res.step = 1; res.fl |= op[1].mem.disp.value < 0 ? LESS : SUM; }
        }
        break;
    case ZYDIS_MNEMONIC_MOV: case ZYDIS_MNEMONIC_MOVSXD: case ZYDIS_MNEMONIC_MOVSX: case ZYDIS_MNEMONIC_MOVZX: case ZYDIS_MNEMONIC_VMOVD: case ZYDIS_MNEMONIC_VMOVQ: case ZYDIS_MNEMONIC_MOVD: case ZYDIS_MNEMONIC_MOVQ:
    case ZYDIS_MNEMONIC_VMOVSS: case ZYDIS_MNEMONIC_VMOVSD: case ZYDIS_MNEMONIC_MOVSS: case ZYDIS_MNEMONIC_MOVSD: case ZYDIS_MNEMONIC_VMOVAPS: case ZYDIS_MNEMONIC_MOVAPS: case ZYDIS_MNEMONIC_VMOVUPS: case ZYDIS_MNEMONIC_MOVUPS:
        res = v[n - 1];
        break;
    case ZYDIS_MNEMONIC_VUCOMISS: case ZYDIS_MNEMONIC_VCOMISS: case ZYDIS_MNEMONIC_UCOMISS: case ZYDIS_MNEMONIC_COMISS: case ZYDIS_MNEMONIC_CMP: case ZYDIS_MNEMONIC_TEST: case ZYDIS_MNEMONIC_VUCOMISD: case ZYDIS_MNEMONIC_VCOMISD: case ZYDIS_MNEMONIC_BT:
        if (n > 1) for (int k = 0; k < 2; k++) if (v[k].arg && v[1 - k].fl & FIXED) me->zero |= v[k].arg;
        return;
    case ZYDIS_MNEMONIC_XOR: case ZYDIS_MNEMONIC_VXORPS: case ZYDIS_MNEMONIC_XORPS: case ZYDIS_MNEMONIC_VPXOR: case ZYDIS_MNEMONIC_PXOR:
        if (op[n - 1].type == ZYDIS_OPERAND_TYPE_REGISTER && op[n - 2].type == ZYDIS_OPERAND_TYPE_REGISTER && op[n - 1].reg.value == op[n - 2].reg.value) { res.fl = FIXED; break; }
        res = both(v[n > 2 ? 1 : 0], v[n - 1]);
        break;
    case ZYDIS_MNEMONIC_SHL: case ZYDIS_MNEMONIC_IMUL: {
        const held_t *y = &v[n > 2 ? 1 : 0], *z = &v[n - 1];
        res = both(*y, *z);
        int64_t by = op[n - 1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ? op[n - 1].imm.value.s : 0;
        if (m == ZYDIS_MNEMONIC_SHL) by = by > 0 && by < 24 ? 1ll << by : 0;
        for (int k = 0; !by && k < 2 && m == ZYDIS_MNEMONIC_IMUL; k++) { /* the size of an object, as the game keeps it */
            const held_t *s = k ? y : z;
            uint32_t size = 0;
            if (s->ft && s->ft - 1 <= l->w->n && l->w->live[s->ft - 1] && l->read(l->me, l->w->live[s->ft - 1] + (uint64_t)(int64_t)s->of, &size, 4) == 4) by = size;
        }
        res.step = by > 0 && by < 0x100000 ? (int32_t)by * (y->step > 0 && y->step < 0x1000 ? y->step : 1) : 1;
        break; }
    case ZYDIS_MNEMONIC_ADD: case ZYDIS_MNEMONIC_SUB:
        if (op[0].type == ZYDIS_OPERAND_TYPE_REGISTER && (v[0].t || (v[1].t && m == ZYDIS_MNEMONIC_ADD))) {
            held_t p = v[0].t ? v[0] : v[1], q = v[0].t ? v[1] : v[0];
            res = p;
            if (op[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) res.d += (int32_t)(m == ZYDIS_MNEMONIC_ADD ? op[1].imm.value.s : -op[1].imm.value.s);
            else { res.step = gcd(res.step, times(&q)); if (!res.step) res.step = 1; }
            break;
        }
        /* fall through */
    case ZYDIS_MNEMONIC_VADDSS: case ZYDIS_MNEMONIC_VSUBSS: case ZYDIS_MNEMONIC_ADDSS: case ZYDIS_MNEMONIC_SUBSS: case ZYDIS_MNEMONIC_VADDSD: case ZYDIS_MNEMONIC_VSUBSD: case ZYDIS_MNEMONIC_INC: case ZYDIS_MNEMONIC_DEC: {
        int sub = m == ZYDIS_MNEMONIC_SUB || m == ZYDIS_MNEMONIC_VSUBSS || m == ZYDIS_MNEMONIC_SUBSS || m == ZYDIS_MNEMONIC_VSUBSD || m == ZYDIS_MNEMONIC_DEC || (m == ZYDIS_MNEMONIC_ADD && op[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op[1].imm.value.s < 0);
        int32_t step = n > 1 ? gcd(times(&v[n > 2 ? 1 : 0]), times(&v[n - 1])) : 1;
        res = both(v[n > 2 ? 1 : 0], n > 1 ? v[n - 1] : (held_t){ .fl = FIXED });
        res.step = op[n - 1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ? 1 : step;
        res.fl |= sub ? LESS : SUM;
        break; }
    case ZYDIS_MNEMONIC_VMINSS: case ZYDIS_MNEMONIC_VMAXSS: case ZYDIS_MNEMONIC_MINSS: case ZYDIS_MNEMONIC_MAXSS: case ZYDIS_MNEMONIC_VMINSD: case ZYDIS_MNEMONIC_VMAXSD:
        res = both(v[n > 2 ? 1 : 0], v[n - 1]);
        res.fl |= LIMIT;
        break;
    default:
        if (cat == ZYDIS_CATEGORY_CMOV) {
            if (v[0].t || v[1].t) { res = v[0].t ? v[0] : v[1]; break; }
            res = both(v[0], v[1]);
            if (v[1].ft && (v[1].fl & LESS)) { res.ft = v[1].ft; res.of = v[1].of; }
            res.fl |= LIMIT;
            break;
        }
        for (int k = 0; k < n && k < 5; k++) res = k ? both(res, v[k]) : v[0];
        res.t = 0;
        res.step = 1;
    }
    if (op[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
        if (!(op[0].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) || op[0].mem.type != ZYDIS_MEMOP_TYPE_MEM) return;
        int b = gpr(op[0].mem.base);
        if (b == 5 || b == 4) { if (op[0].mem.index == ZYDIS_REGISTER_NONE) *slot(l, (int32_t)op[0].mem.disp.value, 1) = res; return; }
        held_t p = where(l, &op[0], next);
        if (p.t != LAST(l->w) || op[0].size / 8 != l->w->size || !meets(p.d, p.step, l->w->n ? l->w->off[l->w->n - 1] : 0)) return;
        uint8_t fl = (uint8_t)(res.fl | (res.ft == p.t && res.of == p.d ? SELF : 0));
        int better = ((fl & SELF) != 0) * 4 + ((fl & LESS) != 0) * 2 + (res.arg != 0) * 3, was = ((me->wfl & SELF) != 0) * 4 + ((me->wfl & LESS) != 0) * 2 + (me->amount != 0) * 3;
        if (!me->writes || better > was) { me->wfl = fl; me->wat = (uint32_t)(a - me->f); }
        me->writes = (uint8_t)(1 + (flt != 0));
        me->amount |= res.arg;
        return;
    }
    for (int k = 0; k < in->operand_count; k++) if (op[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) { held_t *r = reg_of(l, &op[k]); if (r) *r = k ? (held_t){ 0 } : res; }
}

#define LONGEST 0x8000
static void read_function(look_t *l, int i, uint8_t *b) {
    static const uint8_t args[6] = { 7, 6, 2, 1, 8, 9 };
    node_t *me = &l->n[i];
    const uint64_t f = me->f;
    int k = function_of(l->m, f);
    if (k < 0) return;
    size_t len = (uint32_t)k + 1 < l->m->nf ? (size_t)(l->m->f[k + 1] - f) : LONGEST;
    if (len > LONGEST) len = LONGEST;
    len = l->read(l->me, f, b, len);
    memset(l->r, 0, sizeof l->r);
    memset(l->x, 0, sizeof l->x);
    l->ns = l->lost = 0;
    l->me_n = i;
    me->ngive = 0;
    for (int q = 0; q < 6; q++) { l->r[args[q]] = me->in[q]; if (!me->in[q].t) l->r[args[q]].arg = (uint16_t)(16 << q); }
    for (int q = 0; q < 4; q++) l->x[q].arg = (uint16_t)(1 << q);
    for (size_t at = 0; at < len;) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b + at, len - at, &in, op))) { at++; continue; }
        if (in.meta.category == ZYDIS_CATEGORY_UNCOND_BR) {
            uint64_t to = in.raw.imm[0].is_relative ? f + at + in.length + (uint64_t)in.raw.imm[0].value.s : 0;
            if (to && (to < f || to >= f + len)) leaves(l, &l->n[i], f + at, to, 1);
        } else one(l, f + at, &in, op);
        at += in.length;
    }
}

static int by_points(const void *x, const void *y) { const buddy_t *a = x, *b = y; return a->points != b->points ? b->points - a->points : a->f < b->f ? -1 : a->f > b->f; }

int buddy_find(const buddy_map_t *m, const buddy_way_t *w, buddy_read_fn read, void *me, atomic_int *stop, buddy_t *out, int max, int *looked) {
    look_t *l = calloc(1, sizeof *l);
    uint8_t *b = malloc(LONGEST + 16);
    int count = 0;
    if (!l || !b) { free(l); free(b); return -1; }
    l->m = m; l->w = w; l->read = read; l->me = me;
    l->size = 1u << 16;
    l->hash = malloc(l->size * sizeof *l->hash);
    if (!l->hash) { free(l); free(b); return -1; }
    memset(l->hash, 0xff, l->size * sizeof *l->hash);
    for (uint32_t i = 0; i < m->nu; i++) if (m->u[i].to == w->start) { int k = function_of(m, m->u[i].from), q = k < 0 ? -1 : node_of(l, m->f[k], 1); if (q >= 0) l->n[q].todo = 1; }
    int reads = 0;
    for (int more = 1; more && reads < 60000 && !atomic_load(stop);) {
        more = 0;
        for (uint32_t i = 0; i < l->nn && !atomic_load(stop); i++) if (l->n[i].todo && l->n[i].again < 8) { l->n[i].todo = 0; l->n[i].again++; read_function(l, (int)i, b); reads++; more = 1; }
    }
    /* The way that was found need not be the one that the game goes. So also those that get the object before the last
     * one as an argument, go the last step from there, and write the value. That they get the same kind of object is
     * likely, not certain. */
    l->alone = 1;
    if (w->n && w->off[w->n > 1 ? w->n - 2 : 0] >= 0x20) for (uint32_t i = 0; w->n > 1 && i < m->nu && !atomic_load(stop); i++) if (m->u[i].to == (uint64_t)w->off[w->n - 2]) {
        int k = function_of(m, m->u[i].from);
        if (k < 0 || node_of(l, m->f[k], 0) >= 0) continue;
        int q = node_of(l, m->f[k], 1);
        for (int arg = 0; q >= 0 && arg < 4; arg++) {
            memset(l->n[q].in, 0, sizeof l->n[q].in);
            l->n[q].writes = l->n[q].wfl = 0;
            l->n[q].amount = l->n[q].uses = l->n[q].zero = 0;
            l->n[q].in[arg].t = (uint8_t)w->n;
            read_function(l, q, b);
            if (l->n[q].writes) { l->n[q].guess = 1; break; }
        }
        if (q >= 0 && !l->n[q].writes) memset(l->n[q].in, 0, sizeof l->n[q].in);
    }
    l->alone = 0;
    const uint16_t kind = w->flt ? 0x000f : 0x03f0;
    /* Some change what the value is worked out from, and leave it to the next one to write it: they get the same object and
     * an amount that they compare with 0, from a function that gets to the writer as well. */
    for (uint32_t i = 0; i < l->nn; i++) if (!l->n[i].writes && l->n[i].in[0].t == LAST(w) && l->n[i].zero & l->n[i].uses & kind) l->n[i].part = 1;
    /* From those that write, back to all from which one gets there with the same object. */
    for (uint32_t i = 0; i < l->nn; i++) { l->n[i].level = l->n[i].writes ? 0 : 99; if (l->n[i].part) l->n[i].amount |= l->n[i].zero & l->n[i].uses & kind; }
    for (int level = 1, more = 1; more && level < 12; level++) {
        more = 0;
        for (uint32_t i = 0; i < l->nn; i++) for (int g = 0; g < l->n[i].ngive; g++) {
            int c = node_of(l, l->n[i].give[g].to, 0);
            if (c < 0 || c == (int)i || (l->n[c].level >= 99 && !l->n[c].part)) continue;
            for (int s = 0; s < 10; s++) if (l->n[c].amount >> s & 1 && l->n[i].give[g].slot[s] & ~l->n[i].amount) { l->n[i].amount |= l->n[i].give[g].slot[s]; more = 1; }
            if (l->n[c].level < 99 && l->n[c].level + 1 < l->n[i].level) { l->n[i].level = l->n[c].level + 1; l->n[i].next = c; l->n[i].nat = l->n[i].give[g].at; more = 1; }
        }
    }
    for (uint32_t i = 0; i < l->nn; i++) for (int g = 0; g < l->n[i].ngive; g++) { int c = node_of(l, l->n[i].give[g].to, 0); if (c >= 0 && l->n[i].level < 99) l->n[c].callers++; }
    for (uint32_t i = 0; i < l->nn; i++) {
        const node_t *q = &l->n[i];
        if (q->level >= 99 && !(q->part && q->callers)) continue;
        buddy_t r = { .f = q->f, .at = q->f + (q->level ? q->nat : q->wat), .next = q->level && q->level < 99 ? l->n[q->next].f : 0, .arg = -1, .amount = -1, .level = q->level < 99 ? q->level : 1, .callers = q->callers };
        for (int k = 0; k < 6; k++) if (q->in[k].t > (r.arg < 0 ? 0 : r.t + 1)) { r.arg = k; r.t = q->in[k].t - 1; }
        if (r.arg >= 0) {
            int32_t off = r.t ? w->off[r.t - 1] : 0, step = q->in[r.arg].step;
            r.rel = off - q->in[r.arg].d;
            if (step >= 16) r.rel = ((r.rel % step) + step) % step;
        }
        const int s = q->level ? 0 : q->wfl;
        if (q->level >= 99) r.at = q->f;
        r.signs = (q->writes ? B_WRITES : 0) | (q->part ? B_PART : 0) | (q->guess ? B_GUESS : 0) | (s & SELF ? B_OLD : 0) | (s & LESS ? B_LESS : 0) | (s & LIMIT ? B_LIMIT : 0);
        uint16_t how = q->amount & kind;
        if (how) r.signs |= B_AMOUNT; else if ((how = q->zero & q->uses & kind)) r.signs |= B_ZERO; else if ((how = q->uses & kind)) r.signs |= B_USES;
        if (q->zero & kind && how) r.signs |= B_ZERO;
        while (how && !(how & 1 << (r.amount + 1))) r.amount++;
        if (how) r.amount++;
        r.points = (r.arg < 0 ? 0 : r.t == w->n ? 20 : 10) - (q->guess ? 20 : 0) + (r.signs & B_AMOUNT ? 40 : r.signs & B_ZERO ? 25 : r.signs & B_USES ? 10 : 0) + (r.signs & B_AMOUNT && r.signs & B_ZERO ? 5 : 0) + (r.signs & B_OLD ? 20 : 0) + (r.signs & B_LESS && r.signs & B_OLD ? 20 : 0) + (r.callers > 5 ? 10 : r.callers * 2) - 4 * r.level;
        if (count < max) out[count] = r;
        count++;
    }
    if (count < max) max = count;
    qsort(out, (size_t)max, sizeof *out, by_points);
    *looked = (int)l->nn;
    for (uint32_t i = 0; i < l->nn; i++) free(l->n[i].give);
    free(l->n); free(l->hash); free(l); free(b);
    return max;
}
