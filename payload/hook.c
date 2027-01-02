/* A hook: the game jumps to code of our own and back. On Windows one would allocate memory for it with
 * VirtualAllocEx. Here the game itself would have to be made to ask for memory, as a debugger, and that is
 * what leaves a game odd. So the code goes into gaps that are in the game already ("code caves"):
 *
 *   between two functions: compilers begin each function at a multiple of 16 and fill up with int3 (CC),
 *     so there are gaps of up to 15 bytes, thousands of them. A jump takes 5, so longer code is strung
 *     over a few of them: some instructions, jump to the next gap, some more, and so on.
 *   after the last function: the rest of the last page, zeros, which can be thousands of bytes.
 *
 * At the place itself there is room for a jump of 5 bytes only. If the instruction there is shorter, the
 * ones after it have to move along. What moves and depends on where it is (distances to data, jumps) gets
 * corrected. This file only plans; it reads and never writes. */
#include "code.h"
#include "hook.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ITEMS 192
#define JUMP  5
#define NEAR  (4u << 20) /* so far around the place gaps are looked for */
enum { FAR = -1 };       /* an item that leads to an address, not to another item */

/* One instruction. fix: where in it 4 bytes are that hold a distance, or -1. */
typedef struct { uint8_t b[16]; int n, fix, to; uint64_t target, a; } item_t;
typedef struct { item_t i[ITEMS]; int n; char *err; size_t cap; } list_t;

static int fail(list_t *l, const char *why) { snprintf(l->err, l->cap, "%s", why); return -1; }
static item_t *put(list_t *l, const uint8_t *b, int n) {
    static item_t none;
    if (l->n >= ITEMS) return &none; /* noticed at the end */
    item_t *i = &l->i[l->n++];
    memset(i, 0, sizeof *i);
    memcpy(i->b, b, (size_t)n);
    i->n = n;
    i->fix = -1;
    i->to = FAR;
    return i;
}
#define PUT(l, ...) put(l, (const uint8_t[]){ __VA_ARGS__ }, (int)sizeof((const uint8_t[]){ __VA_ARGS__ }))
static void jump(list_t *l, uint64_t target) { item_t *i = PUT(l, 0xe9, 0, 0, 0, 0); i->fix = 1; i->target = target; }

static int read_one(const uint8_t *b, size_t n, ZydisDecodedInstruction *in, ZydisDecodedOperand *op) { code_ready(); return ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b, n, in, op)); }

/* An instruction from address a that will run somewhere else. */
static int moved(list_t *l, const uint8_t *b, uint64_t a, const ZydisDecodedInstruction *in) {
    uint64_t next = a + in->length;
    if (in->meta.category == ZYDIS_CATEGORY_CALL) return fail(l, "a call would have to move here, and a call can't be moved");
    if (in->raw.imm[0].size && in->raw.imm[0].is_relative) {
        uint64_t to = next + (uint64_t)in->raw.imm[0].value.s;
        item_t *i;
        if (in->raw.imm[0].size == 32) { i = put(l, b, in->length); i->fix = in->raw.imm[0].offset; }
        else if (in->opcode == 0xeb) { i = PUT(l, 0xe9, 0, 0, 0, 0); i->fix = 1; }
        else if ((in->opcode & 0xf0) == 0x70) { i = PUT(l, 0x0f, (uint8_t)(0x80 | (in->opcode & 15)), 0, 0, 0, 0); i->fix = 2; }
        else return fail(l, "there is a loop instruction, which can't be moved");
        i->target = to;
        return 0;
    }
    item_t *i = put(l, b, in->length);
    if (in->attributes & ZYDIS_ATTRIB_HAS_MODRM && in->raw.modrm.mod == 0 && in->raw.modrm.rm == 5) {
        i->fix = in->raw.disp.offset;
        i->target = next + (uint64_t)in->raw.disp.value;
    }
    return 0;
}

/* Does anything after b read the flags as they were before? When in doubt, yes. */
static int flags_live(const uint8_t *b, size_t n) {
    const ZydisAccessedFlagsMask all = ZYDIS_CPUFLAG_CF | ZYDIS_CPUFLAG_PF | ZYDIS_CPUFLAG_AF | ZYDIS_CPUFLAG_ZF | ZYDIS_CPUFLAG_SF | ZYDIS_CPUFLAG_OF;
    ZydisAccessedFlagsMask open = all;
    ZydisDecodedInstruction in;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    for (size_t p = 0; p < n; p += in.length) {
        if (!read_one(b + p, n - p, &in, op)) return 1;
        if (in.cpu_flags && in.cpu_flags->tested & open) return 1;
        if (in.meta.category == ZYDIS_CATEGORY_RET || in.meta.category == ZYDIS_CATEGORY_CALL) return 0;
        if (in.meta.category == ZYDIS_CATEGORY_UNCOND_BR || in.meta.category == ZYDIS_CATEGORY_COND_BR) return 1;
        if (in.cpu_flags) open &= ~(in.cpu_flags->modified | in.cpu_flags->set_0 | in.cpu_flags->set_1 | in.cpu_flags->undefined);
        if (!open) return 0;
    }
    return 1;
}

/* "Only up": compare first, and leave the write out when it would be less.
 *   mov [m], r         cmp r, [m];      jl
 *   vmovss [m], x      vcomiss x, [m];  jb
 *   add [m], r         test r, r;       js        */
static int only_up(list_t *l, const uint8_t *b, uint64_t a, const ZydisDecodedInstruction *in, const ZydisDecodedOperand *op, int live) {
    static const char *const no = "this only works for an instruction that writes a register to memory, such as mov [rax+C], ecx";
    uint8_t c[16];
    int n = in->length, at = in->raw.modrm.offset - 1;
    if (in->mnemonic == ZYDIS_MNEMONIC_DEC || in->mnemonic == ZYDIS_MNEMONIC_SUB) return fail(l, "this instruction can only count down, so \"Do nothing\" does the same");
    if (in->operand_count_visible != 2 || op[0].type != ZYDIS_OPERAND_TYPE_MEMORY || op[1].type != ZYDIS_OPERAND_TYPE_REGISTER || at < 0 || in->attributes & ZYDIS_ATTRIB_HAS_LOCK) return fail(l, no);
    if (op[0].mem.segment != ZYDIS_REGISTER_DS && op[0].mem.segment != ZYDIS_REGISTER_SS) return fail(l, no);
    memcpy(c, b, (size_t)n);
    ZydisMnemonic want;
    uint8_t skip;
    if (in->mnemonic == ZYDIS_MNEMONIC_MOV && (b[at] == 0x89 || b[at] == 0x88)) { c[at] = (uint8_t)(b[at] - 0x89 + 0x3b); want = ZYDIS_MNEMONIC_CMP; skip = 0x8c; }
    else if (in->mnemonic == ZYDIS_MNEMONIC_VMOVSS && b[at] == 0x11 && in->encoding == ZYDIS_INSTRUCTION_ENCODING_VEX) { c[at] = 0x2f; c[at - 1] &= 0xfc; want = ZYDIS_MNEMONIC_VCOMISS; skip = 0x82; }
    else if (in->mnemonic == ZYDIS_MNEMONIC_MOVSS && b[at] == 0x11 && b[0] == 0xf3) { memmove(c, b + 1, (size_t)--n); c[at - 1] = 0x2f; want = ZYDIS_MNEMONIC_COMISS; skip = 0x82; }
    else if (in->mnemonic == ZYDIS_MNEMONIC_ADD && b[at] == 0x01 && op[1].size >= 32) {
        int r = ZydisRegisterGetId(op[1].reg.value);
        n = 3;
        c[0] = (uint8_t)(0x40 | (op[1].size == 64 ? 8 : 0) | (r > 7 ? 5 : 0));
        c[1] = 0x85;
        c[2] = (uint8_t)(0xc0 | (r & 7) << 3 | (r & 7));
        want = ZYDIS_MNEMONIC_TEST;
        skip = 0x88;
    } else return fail(l, no);
    ZydisDecodedInstruction t;
    ZydisDecodedOperand to[ZYDIS_MAX_OPERAND_COUNT];
    if (!read_one(c, sizeof c, &t, to) || t.mnemonic != want || t.length != n) return fail(l, "this instruction is written in a way that memps doesn't know yet");
    if (live && op[0].mem.base == ZYDIS_REGISTER_RSP) return fail(l, "this instruction uses the stack, which can't be done here yet");
    /* Below rsp lie 128 bytes that belong to the function, so the flags are kept beyond them. */
    if (live) { PUT(l, 0x48, 0x8d, 0x64, 0x24, 0x80); PUT(l, 0x9c); }
    if (moved(l, c, a - (uint64_t)n + in->length, &t)) return -1; /* a distance in it is to the same place */
    item_t *j = PUT(l, 0x0f, skip, 0, 0, 0, 0);
    j->fix = 2;
    if (moved(l, b, a, in)) return -1;
    j->to = l->n;
    if (live) { PUT(l, 0x9d); PUT(l, 0x48, 0x8d, 0xa4, 0x24, 0x80, 0, 0, 0); }
    return 0;
}

/* Bytes that the user gave. Jumps among them may be cut apart, so they get to know their aim. */
static int own_code(list_t *l, const uint8_t *b, int n) {
    int first = l->n, at[ITEMS], k = 0;
    for (int p = 0; p < n; k++) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        if (k == ITEMS || !read_one(b + p, (size_t)(n - p), &in, op)) return fail(l, "these bytes aren't whole instructions");
        if (in.meta.category == ZYDIS_CATEGORY_CALL && in.raw.imm[0].is_relative) return fail(l, "a call to a distance can't be used here, as it isn't known yet where the code will be");
        if (in.attributes & ZYDIS_ATTRIB_HAS_MODRM && in.raw.modrm.mod == 0 && in.raw.modrm.rm == 5) return fail(l, "an address relative to the instruction can't be used here, as it isn't known yet where the code will be");
        if (in.meta.category == ZYDIS_CATEGORY_CALL) put(l, b + p, in.length);
        else if (moved(l, b + p, (uint64_t)p, &in)) return -1;
        at[k] = p;
        p += in.length;
    }
    for (int i = first; i < l->n; i++) {
        if (l->i[i].fix < 0) continue;
        int q = 0;
        while (q < k && (uint64_t)at[q] != l->i[i].target) q++;
        if (q == k && l->i[i].target != (uint64_t)n) return fail(l, "a jump in it leads neither to one of its own instructions nor to its end");
        l->i[i].to = first + q;
    }
    return 0;
}

/* What is typed. The game has to find its flags as it left them, and below rsp lie 128 bytes that belong to
 * the function. So if need be, both are put out of the way around our code, but not around the old
 * instruction: that has to find everything as it was.
 *   put away - ours - put back - old - put away - ours - put back
 * Jumps from ours to ours stay inside; one to `old` or `back` leads to the putting back before it. */
static void away(list_t *l, int calls) { /* lea rsp, [rsp-80]; pushfq. A function that gets called wants rsp to be a multiple of 16 */
    if (calls) PUT(l, 0x48, 0x8d, 0xa4, 0x24, 0x78, 0xff, 0xff, 0xff); else PUT(l, 0x48, 0x8d, 0x64, 0x24, 0x80);
    PUT(l, 0x9c);
}
static void again(list_t *l, int calls) { PUT(l, 0x9d); PUT(l, 0x48, 0x8d, 0xa4, 0x24, calls ? 0x88 : 0x80, 0, 0, 0); } /* popfq; lea rsp, [rsp+80] */
typedef struct { int map[ASM_MAX + 1], at[ASM_MAX], wrap, open, calls; } typed_t;

static int is_jump(const asm_t *c) { return c->fix >= 0 && (c->b[0] == 0xe9 || (c->b[0] == 0x0f && (c->b[1] & 0xf0) == 0x80)); }
static int is_ret(const asm_t *c) { return (c->n == 1 && c->b[0] == 0xc3) || (c->n == 3 && c->b[0] == 0xc2); }

/* While things are put away, the game's stack is out of reach, so what is pushed has to be popped, and no more.
 * Follows the text, and jumps ahead. */
static int balanced(const asm_t *c, int n) {
    enum { NEVER = -100000 };
    int in_from[ASM_MAX + 1], now = 0;
    for (int i = 0; i <= n; i++) in_from[i] = NEVER;
    for (int i = 0; i <= n; i++) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        if (in_from[i] != NEVER) { if (now != NEVER && now != in_from[i]) return 0; now = in_from[i]; }
        if (now != NEVER && (i == n || c[i].old || is_ret(&c[i]) || (is_jump(&c[i]) && c[i].to < 0)) && now) return 0;
        if (i == n || c[i].old || now == NEVER || !read_one(c[i].b, sizeof c[i].b, &in, op)) continue;
        int size = in.operand_width == 16 ? 2 : 8;
        if (in.meta.category == ZYDIS_CATEGORY_PUSH) now += size;
        if (in.meta.category == ZYDIS_CATEGORY_POP) now -= size;
        if (now < 0) return 0;
        if (is_jump(&c[i]) && c[i].to > i) { if (in_from[c[i].to] != NEVER && in_from[c[i].to] != now) return 0; in_from[c[i].to] = now; }
        if (in.meta.category == ZYDIS_CATEGORY_UNCOND_BR || in.meta.category == ZYDIS_CATEGORY_RET) now = NEVER;
    }
    return 1;
}

static int typed(list_t *l, typed_t *t, const asm_t *c, int n, int raw, const uint8_t *b, size_t got, uint64_t a, const ZydisDecodedInstruction *old) {
    int flags = 0, stack = 0, rsp = 0, olds = 0, calls = 0, leaves = 0;
    for (int i = 0; i < n; i++) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        if (c[i].old) { olds++; continue; }
        if (!read_one(c[i].b, sizeof c[i].b, &in, op)) return fail(l, "this can't be read back");
        if (in.cpu_flags && (in.cpu_flags->modified | in.cpu_flags->set_0 | in.cpu_flags->set_1 | in.cpu_flags->undefined)) flags = 1;
        if (in.meta.category == ZYDIS_CATEGORY_PUSH || in.meta.category == ZYDIS_CATEGORY_POP || in.meta.category == ZYDIS_CATEGORY_CALL) stack = 1;
        if (in.meta.category == ZYDIS_CATEGORY_CALL) calls = flags = 1;
        else if (is_jump(&c[i]) && c[i].to < 0) leaves = 1; /* who knows what is needed there */
        for (int k = 0; k < in.operand_count_visible; k++) rsp |= op[k].type == ZYDIS_OPERAND_TYPE_MEMORY ? op[k].mem.base == ZYDIS_REGISTER_RSP : op[k].type == ZYDIS_OPERAND_TYPE_REGISTER && ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, op[k].reg.value) == ZYDIS_REGISTER_RSP;
    }
    int live = leaves || (olds && flags_live(b, got)) || flags_live(b + old->length, got - old->length);
    memset(t, 0, sizeof *t);
    t->calls = calls;
    t->wrap = !raw && (stack || (flags && live));
    if (t->wrap && rsp) return fail(l, "your code uses rsp, but rsp is somewhere else while the flags are kept. Untick \"Keep the flags\" and see to them yourself");
    if (t->wrap && !balanced(c, n)) return fail(l, "your code doesn't take off the stack what it puts there, no more and no less. Untick \"Keep the flags\" to work with the game's stack");
    for (int i = 0; i < n; i++) {
        if (c[i].old) {
            t->map[i] = t->open || !t->wrap ? l->n : FAR;
            if (t->open && t->wrap) again(l, calls);
            t->open = 0;
            if (moved(l, b, a, old)) return -1;
            continue;
        }
        if (!t->open && t->wrap) away(l, calls);
        t->open = 1;
        t->map[i] = l->n;
        if (t->wrap && is_ret(&c[i])) again(l, calls);
        t->at[i] = l->n;
        item_t *o = put(l, c[i].b, c[i].n);
        o->fix = c[i].fix;
        o->target = c[i].target;
    }
    t->map[n] = l->n;
    if (t->open && t->wrap) again(l, calls);
    return 0;
}
/* Behind all that: how jumps get out of ours when things are put away. rest: the first item after what was
 * typed. One to `back` needs this only if the end isn't ours, one to the game always does. */
static void ways_out(list_t *l, typed_t *t, const asm_t *c, int n, int rest) {
    int back = 0;
    if (!t->wrap) return;
    for (int i = 0; i < n; i++) {
        if (c[i].old) continue;
        if (c[i].to == n) back = 1;
        if (!is_jump(&c[i]) || c[i].to >= 0) continue;
        if (t->at[i] < l->n) l->i[t->at[i]].to = l->n;
        again(l, t->calls);
        jump(l, c[i].target);
    }
    if (!back || t->open) return;
    t->map[n] = l->n;
    again(l, t->calls);
    jump(l, 0);
    if (l->n < ITEMS) l->i[l->n - 1].to = rest;
}
/* Once everything has its place in the list: the jumps in it. */
static int aim(list_t *l, const typed_t *t, const asm_t *c, int n) {
    for (int i = 0; i < n; i++) {
        if (c[i].old || c[i].fix < 0 || c[i].to < 0) continue;
        if (t->map[c[i].to] == FAR) return fail(l, "a jump back to an \"old\" that comes first isn't possible");
        l->i[t->at[i]].to = t->map[c[i].to];
    }
    return 0;
}

/* ---------- gaps ---------- */

typedef struct { uint64_t a; int len, used; uint8_t fill; } gap_t;

/* Goes through the items and puts them into the gaps in turn. Returns how many gaps, 0: they don't suffice. */
static int lay(list_t *l, gap_t *g, int n) {
    int k = 0, i = 0;
    for (; k < n && i < l->n; k++) {
        int p = 0, first = i;
        while (i < l->n) {
            int rest = 0;
            for (int q = i; q < l->n; q++) rest += l->i[q].n;
            if (p + (rest <= g[k].len - p ? 0 : l->i[i].n + JUMP) > g[k].len) break;
            l->i[i].a = g[k].a + (uint64_t)p;
            p += l->i[i++].n;
        }
        if (i == first) return 0; /* an instruction that is too long for it */
        g[k].used = p + (i < l->n ? JUMP : 0);
    }
    return i == l->n ? k : 0;
}
static void number(uint8_t *b, uint64_t from, uint64_t to) { int32_t d = (int32_t)(int64_t)(to - from); memcpy(b, &d, 4); }

/* The stretch of code around a. */
static int stretch(int pid, uint64_t a, uint64_t *lo, uint64_t *hi) {
    int n = 0, ok = 0;
    map_t *m = code_areas(pid, &n);
    for (int i = 0; m && i < n; i++) if (a >= m[i].start && a < m[i].end) { *lo = m[i].start; *hi = m[i].end; ok = 1; }
    free(m);
    return ok;
}

/* Gaps between functions, the nearest first. They end where the next function begins, at a multiple of 16. */
static int between(int pid, uint64_t a, const mod_t *in, int least, int (*taken)(uint64_t, uint64_t), gap_t *g, int want) {
    enum { STEP = 1 << 16 };
    uint8_t *b = malloc(STEP);
    int n = 0;
    uint64_t lo = 0, hi = 0;
    if (!stretch(pid, a, &lo, &hi)) { free(b); return 0; }
    if (lo < in->base) lo = in->base;
    if (hi > in->base + in->size) hi = in->base + in->size;
    for (uint64_t k = 0; b && n < want && k <= NEAR / STEP * 2; k++) {
        uint64_t from = (a & ~(uint64_t)(STEP - 1)) + (k & 1 ? (k + 1) / 2 * STEP : 0) - (k & 1 ? 0 : k / 2 * STEP);
        uint64_t to = from + STEP;
        if (to <= lo || from >= hi) continue;
        if (from < lo) from = (lo + 15) & ~15ull;
        if (to > hi) to = hi;
        int size = (int)(to - from);
        if (sys_read(pid, from, b, (size_t)size) != (size_t)size) continue;
        for (int e = 32; e < size && n < want; e += 16) {
            int len = 0;
            while (len < 15 && b[e - 1 - len] == 0xcc) len++;
            /* The one before the gap has to be the end of a function: ret, a jump, or ud2. */
            if (len < least || b[e] == 0xcc) continue;
            uint64_t at = from + (uint64_t)(e - len);
            int p = e - len, end = b[p - 1] == 0xc3 || (p >= 5 && b[p - 5] == 0xe9) || (p >= 2 && (b[p - 2] == 0xeb || (b[p - 2] == 0x0f && b[p - 1] == 0x0b) || (b[p - 2] == 0xff && (b[p - 1] & 0xf8) == 0xe0))) || (p >= 5 && b[p - 5] == 0xe8);
            if (end && !taken(at, from + (uint64_t)e)) g[n++] = (gap_t){ at, len, 0, 0xcc };
        }
    }
    free(b);
    return n;
}

/* The zeros after the last function, in an area that can only be run. In a PS4 game its constants lie behind the code,
 * in the same area, and whole pages of zeros may follow. */
static int behind(int pid, const mod_t *in, int need, int (*taken)(uint64_t, uint64_t), gap_t *g) {
    int n = 0, found = 0;
    map_t *m = code_areas(pid, &n);
    const uint64_t most = 64 * SYS_PAGE;
    uint8_t *b = malloc(SYS_PAGE);
    for (int i = 0; m && b && i < n && !found; i++) {
        if (m[i].start < in->base || m[i].end > in->base + in->size || m[i].prot & MAP_W) continue;
        uint64_t last = m[i].end; /* where the zeros begin */
        while (last > m[i].start && m[i].end - last < most && sys_read(pid, last - SYS_PAGE, b, SYS_PAGE) == SYS_PAGE) {
            size_t z = 0;
            while (z < SYS_PAGE && !b[SYS_PAGE - 1 - z]) z++;
            last -= z;
            if (z < SYS_PAGE) break;
        }
        if (last % SYS_PAGE == 0 && last != m[i].end && (sys_read(pid, last - 1, b, 1) != 1 || !*b)) continue; /* an area without any code may be something else */
        uint64_t at = (last + 31) & ~15ull; /* zeros may belong to the last instruction */
        if (m[i].end - last > SYS_PAGE) at += 256; /* or to the last of the constants; there is enough */
        while (at + (uint64_t)need <= m[i].end && taken(at, at + (uint64_t)need)) at += 16;
        if (at + (uint64_t)need > m[i].end) continue;
        *g = (gap_t){ at, need, 0, 0 };
        found = 1;
    }
    free(b);
    free(m);
    return found;
}

uint64_t hook_room(int pid, int need, int (*taken)(uint64_t, uint64_t)) {
    int n = 0;
    mod_t *m = mod_list(pid, &n);
    gap_t g = { 0 };
    for (int i = 0; m && i < n && !g.a; i++) if (!strcmp(m[i].name, "eboot.bin")) behind(pid, &m[i], need, taken, &g);
    free(m);
    return g.a;
}

/* Does an instruction begin at i? What looks like a jump may be the inside of something else. Decoding falls
 * into step after a few instructions wherever one begins, so begin at 16 places before it; if only one of them
 * gets to i, say yes. */
static int begins(const uint8_t *b, int i, int n) {
    if (i < 200) return 1;
    for (int k = 0; k < 16; k++) {
        int p = i - 180 - k;
        while (p < i) { int l = code_length(b + p, (size_t)(n - p)); p += l ? l : 1; }
        if (p == i) return 1;
    }
    return 0;
}

/* Does a jump nearby lead to between from and to? It would land in the middle of ours. Looks at every
 * byte, and says yes too often rather than too seldom. */
static int entered(int pid, uint64_t from, uint64_t to) {
    enum { SIDE = 1 << 15 };
    uint8_t *b = calloc(1, SIDE * 2);
    uint64_t at = from - SIDE, lo = 0, hi = 0;
    int yes = !b || !stretch(pid, from, &lo, &hi);
    if (!yes) {
        if (lo < at) lo = at;
        if (hi > at + SIDE * 2) hi = at + SIDE * 2;
        yes = sys_read(pid, lo, b + (lo - at), (size_t)(hi - lo)) != (size_t)(hi - lo);
    }
    for (int i = 0; b && i + 6 < SIDE * 2 && !yes; i++) {
        uint64_t a = at + (uint64_t)i, t = 0;
        int32_t d;
        if ((b[i] & 0xf0) == 0x70 || b[i] == 0xeb) t = a + 2 + (uint64_t)(int64_t)(int8_t)b[i + 1];
        if (t >= from && t < to && begins(b, i, SIDE * 2)) yes = 1;
        if (b[i] == 0xe9 || b[i] == 0xe8) { memcpy(&d, b + i + 1, 4); t = a + 5 + (uint64_t)(int64_t)d; }
        else if (b[i] == 0x0f && (b[i + 1] & 0xf0) == 0x80) { memcpy(&d, b + i + 2, 4); t = a + 6 + (uint64_t)(int64_t)d; }
        if (t >= from && t < to && begins(b, i, SIDE * 2)) yes = 1;
    }
    free(b);
    return yes;
}

int hook_plan(int pid, uint64_t a, const char *how, const uint8_t *own, int nown, int keep, const asm_t *code, int ncode, int raw, int (*taken)(uint64_t from, uint64_t to), piece_t *out, int most, int longest, char *err, size_t cap) {
    uint8_t b[256] = { 0 };
    ZydisDecodedInstruction in;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    list_t l = { .n = 0, .err = err, .cap = cap };
    int nm = 0;
    size_t got = sys_read(pid, a, b, sizeof b);
    if (!code_in(pid, a) || got < 32 || !read_one(b, got, &in, op)) return fail(&l, "there is no instruction of the game at this address");
    typed_t t;
    int len = in.length, up = !strcmp(how, "up"), typing = !strcmp(how, "asm");
    if (typing) { if (asm_reach(pid, a, code, ncode, err, cap) || typed(&l, &t, code, ncode, raw, b, got, a, &in)) return -1; }
    else if (up ? only_up(&l, b, a, &in, op, flags_live(b + len, got - (size_t)len)) : own_code(&l, own, nown)) return -1;
    if (!up && !typing && !nown) return fail(&l, "write bytes in hex");
    if (!up && !typing && keep && moved(&l, b, a, &in)) return -1;
    int over = in.meta.category == ZYDIS_CATEGORY_RET || in.meta.category == ZYDIS_CATEGORY_UNCOND_BR; /* nothing follows it */
    int rest = l.n;
    while (len < JUMP) {
        if (over) { if (b[len] != 0xcc && b[len] != 0x90) return fail(&l, "there is no room for a jump at this place"); len++; continue; }
        if (!read_one(b + len, got - (size_t)len, &in, op)) return fail(&l, "what follows can't be read");
        if (moved(&l, b + len, a + (uint64_t)len, &in)) return -1;
        over = in.meta.category == ZYDIS_CATEGORY_RET || in.meta.category == ZYDIS_CATEGORY_UNCOND_BR;
        len += in.length;
    }
    int first = code_length(b, got);
    if (len > first && entered(pid, a + (uint64_t)first, a + (uint64_t)len)) return fail(&l, "a jump of the game seems to lead to right behind this instruction, so there is no room for ours");
    jump(&l, a + (uint64_t)len);
    if (typing) {
        ways_out(&l, &t, code, ncode, rest);
        if (l.n >= ITEMS) return fail(&l, "that is too long");
        if (aim(&l, &t, code, ncode)) return -1;
    }
    if (l.n >= ITEMS) return fail(&l, "that is too long");

    mod_t *mods = mod_list(pid, &nm);
    const mod_t *m = mods ? mod_in(mods, nm, a) : NULL;
    gap_t g[96];
    if (most > 97) most = 97;
    int need = 0, long_one = 0, n = 0;
    for (int i = 0; i < l.n; i++) { need += l.i[i].n; if (l.i[i].n > long_one) long_one = l.i[i].n; }
    if (m && !m->system) {
        if (longest > 64 && need <= longest && behind(pid, m, need, taken, g)) n = lay(&l, g, 1); /* for something that long, all in one place */
        /* Bigger gaps first: fewer jumps. */
        for (int least = 15; least >= 10 && !n; least--) if (long_one + JUMP <= least || need <= least) { int c = between(pid, a, m, least, taken, g, most - 1); if (c) n = lay(&l, g, c); }
        if (!n && need <= longest && behind(pid, m, need, taken, g)) n = lay(&l, g, 1);
    }
    free(mods);
    if (!n) return fail(&l, "no gaps in the game's code were found that this fits into");

    memset(out, 0, sizeof *out * (size_t)most);
    out[0].a = a;
    out[0].len = len;
    memcpy(out[0].was, b, (size_t)len);
    memset(out[0].now, 0x90, (size_t)len);
    out[0].now[0] = 0xe9;
    number(out[0].now + 1, a + JUMP, g[0].a);
    for (int k = 0; k < n; k++) {
        piece_t *p = &out[k + 1];
        p->a = g[k].a;
        p->len = g[k].used;
        memset(p->was, g[k].fill, (size_t)p->len);
        for (int i = 0; i < l.n; i++) {
            item_t *t = &l.i[i];
            if (t->a < p->a || t->a >= p->a + (uint64_t)p->len) continue;
            if (t->fix >= 0) number(t->b + t->fix, t->a + (uint64_t)t->n, t->to == FAR ? t->target : l.i[t->to].a);
            memcpy(p->now + (t->a - p->a), t->b, (size_t)t->n);
        }
        if (k + 1 < n) { uint8_t *j = p->now + p->len - JUMP; j[0] = 0xe9; number(j + 1, p->a + (uint64_t)p->len, g[k + 1].a); }
    }
    return n + 1;
}
