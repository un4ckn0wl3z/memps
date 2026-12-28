/* A small assembler, as in Cheat Engine: what is typed looks like what the page shows.
 *
 *     cmp ecx, [rax+C]     ; numbers are in hex, #30 is decimal, (float)1.5 are the bits of a float
 *     jl back              ; back: on to where the game goes on
 *     old                  ; the instruction that is replaced
 *   again:                 ; a label
 *     inc dword ptr [eboot.bin+1A2B30]
 *
 * Zydis turns one instruction into bytes. Here is what it leaves to others: reading the text, finding out how
 * big a value in memory is when that isn't said, and distances, which are only known once it is settled
 * where the code will be. */
#include "asm.h"
#include "code.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct { char name[32]; int at; } label_t;
typedef struct { ZydisEncoderOperand o; int sized; uint64_t target; int aims; char label[32]; } arg_t; /* aims 1: target, 2: label */

static int fail(char *err, size_t cap, int line, const char *why, const char *what) { snprintf(err, cap, "line %d: %s%s%.60s", line, why, what && *what ? ": " : "", what ? what : ""); return -1; }

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    for (size_t n = strlen(s); n && isspace((unsigned char)s[n - 1]);) s[--n] = 0;
    return s;
}

static ZydisRegister reg_of(const char *s) {
    for (int r = 1; r <= ZYDIS_REGISTER_MAX_VALUE; r++) { const char *n = ZydisRegisterGetString((ZydisRegister)r); if (n && !strcasecmp(n, s)) return (ZydisRegister)r; }
    return ZYDIS_REGISTER_NONE;
}

/* jne is jnz, setg is setnle, and so on: the processor has 16 conditions, and people more names for them. */
static ZydisMnemonic mnemonic_of(const char *s) {
    static const char *const same[][2] = { { "e", "z" }, { "ne", "nz" }, { "g", "nle" }, { "ge", "nl" }, { "nge", "l" }, { "ng", "le" }, { "a", "nbe" }, { "ae", "nb" }, { "nae", "b" }, { "na", "be" }, { "c", "b" }, { "nc", "nb" }, { "pe", "p" }, { "po", "np" } };
    static const char *const kinds[] = { "j", "set", "cmov" };
    char t[32];
    snprintf(t, sizeof t, "%s", !strcasecmp(s, "movabs") ? "mov" : !strcasecmp(s, "retn") ? "ret" : !strcasecmp(s, "sal") ? "shl" : s);
    for (int k = 0; k < 3; k++) {
        size_t n = strlen(kinds[k]);
        if (strncasecmp(s, kinds[k], n)) continue;
        for (size_t i = 0; i < sizeof same / sizeof *same; i++) if (!strcasecmp(s + n, same[i][0])) snprintf(t, sizeof t, "%s%s", kinds[k], same[i][1]);
    }
    for (int m = 1; m <= ZYDIS_MNEMONIC_MAX_VALUE; m++) { const char *n = ZydisMnemonicGetString((ZydisMnemonic)m); if (n && !strcasecmp(n, t)) return (ZydisMnemonic)m; }
    return ZYDIS_MNEMONIC_INVALID;
}

/* 1F, 0x1F, -1F, #31, (float)1.5 */
static int number_of(const char *s, int64_t *v) {
    char *end;
    if (!strncasecmp(s, "(float)", 7)) {
        float f = strtof(s + 7, &end);
        uint32_t bits;
        memcpy(&bits, &f, 4);
        *v = bits;
        return s[7] && !*end ? 0 : -1;
    }
    int minus = *s == '-';
    if (minus || *s == '+') s++;
    int base = *s == '#' ? 10 : 16;
    if (*s == '#') s++;
    if (base == 16 && s[0] == '0' && (s[1] | 32) == 'x') s += 2;
    if (!isxdigit((unsigned char)*s) || strlen(s) > 20 || strspn(s, base == 10 ? "0123456789" : "0123456789abcdefABCDEF") != strlen(s) || (base == 16 && strlen(s) > 16)) return -1;
    uint64_t u = strtoull(s, &end, base);
    *v = minus ? (int64_t)(0 - u) : (int64_t)u;
    return 0;
}

/* eboot.bin+1A2B30, or an address as it is. */
static int address_of(int pid, const char *s, uint64_t *a) {
    path_t w;
    int k = addr_parse(s, a, &w);
    if (k == 1) return 0;
    if (k != 2 || w.n) return -1;
    uint64_t base = mod_base(pid, w.mod);
    *a = base + w.base;
    return base ? 0 : -1;
}

/* What is between [ and ]. */
static const char *memory(int pid, char *s, arg_t *o) {
    char whole[160], *p = s;
    int regs = 0;
    int64_t sum = 0;
    snprintf(whole, sizeof whole, "%s", s);
    o->o.type = ZYDIS_OPERAND_TYPE_MEMORY;
    if (!*s) return "there is nothing between the brackets";
    for (int minus = 0; *p;) {
        char t[80];
        size_t n = strcspn(p, "+-");
        if (n >= sizeof t) return "this address can't be read";
        memcpy(t, p, n);
        t[n] = 0;
        char *w = trim(t), *star = strchr(w, '*');
        int64_t v;
        if (*w) {
            if (star) *star = 0;
            ZydisRegister r = reg_of(trim(w));
            int scale = 1;
            if (star) { char *f = trim(star + 1); scale = strlen(f) == 1 ? *f - '0' : 0; if (scale != 1 && scale != 2 && scale != 4 && scale != 8) return "a register can be taken times 1, 2, 4 or 8"; }
            if (r) {
                if (minus) return "a register can't be taken away";
                if (r == ZYDIS_REGISTER_RIP) return "write the address itself instead of rip";
                if (!o->o.mem.base && !star) o->o.mem.base = r;
                else if (!o->o.mem.index) { o->o.mem.index = r; o->o.mem.scale = (ZyanU8)scale; }
                else if (!o->o.mem.base && scale == 1) o->o.mem.base = r;
                else return "there are too many registers in the brackets";
                regs++;
            } else if (star) return "only a register can be multiplied";
            else if (number_of(w, &v) == 0) sum += minus ? -v : v;
            else if (regs) return "a module and a register can't be mixed; use lea first";
            else { regs = -1; break; } /* eboot.bin+... */
        } else if (p != s || !p[n]) return "this address can't be read";
        p += n;
        if (!*p) break;
        minus = *p++ == '-';
        if (!*p) return "this address can't be read";
    }
    if (regs > 0) {
        /* rsp can't be the one that is multiplied, so if it comes second, turn them around. */
        if (o->o.mem.index == ZYDIS_REGISTER_RSP && o->o.mem.scale == 1) { ZydisRegister r = o->o.mem.base; o->o.mem.base = o->o.mem.index; o->o.mem.index = r; }
        if (sum > INT32_MAX || sum < INT32_MIN) return "this number is too big for an offset";
        o->o.mem.displacement = sum;
        return NULL;
    }
    if (address_of(pid, trim(whole), &o->target)) return "this address can't be read, or the module isn't loaded";
    o->aims = 1;
    o->o.mem.base = ZYDIS_REGISTER_RIP;
    return NULL;
}

static const char *operand(int pid, char *s, int branch, arg_t *o) {
    static const struct { const char *name; int size; } sizes[] = { { "byte", 1 }, { "word", 2 }, { "dword", 4 }, { "qword", 8 }, { "xmmword", 16 }, { "ymmword", 32 }, { "fword", 6 }, { "tbyte", 10 } };
    memset(o, 0, sizeof *o);
    s = trim(s);
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        size_t n = strlen(sizes[i].name);
        if (strncasecmp(s, sizes[i].name, n) || (!isspace((unsigned char)s[n]) && s[n] != '[')) continue;
        char *q = trim(s + n);
        if (!strncasecmp(q, "ptr", 3)) q = trim(q + 3);
        if (*q != '[') break;
        o->sized = sizes[i].size;
        s = q;
        break;
    }
    size_t n = strlen(s);
    if (*s == '[') {
        if (s[n - 1] != ']') return "the ] is missing";
        s[n - 1] = 0;
        o->o.mem.size = (ZyanU16)o->sized;
        return memory(pid, s + 1, o);
    }
    ZydisRegister r = reg_of(s);
    if (r) { o->o.type = ZYDIS_OPERAND_TYPE_REGISTER; o->o.reg.value = r; return NULL; }
    o->o.type = ZYDIS_OPERAND_TYPE_IMMEDIATE;
    if (branch) {
        if (address_of(pid, s, &o->target) == 0) o->aims = 1;
        if (n < sizeof o->label && strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == n) { strcpy(o->label, s); if (!o->aims) o->aims = 2; } /* face: a label or an address, see below */
        return o->aims ? NULL : "this is neither a label nor an address";
    }
    return number_of(s, &o->o.imm.s) ? "this can't be read; numbers are in hex, with # in decimal" : NULL;
}

static int bits(ZydisRegister r) { return ZydisRegisterGetWidth(ZYDIS_MACHINE_MODE_LONG_64, r); }
static int general(const arg_t *o) {
    if (o->o.type != ZYDIS_OPERAND_TYPE_REGISTER) return 0;
    ZydisRegisterClass c = ZydisRegisterGetClass(o->o.reg.value);
    return c == ZYDIS_REGCLASS_GPR8 || c == ZYDIS_REGCLASS_GPR16 || c == ZYDIS_REGCLASS_GPR32 || c == ZYDIS_REGCLASS_GPR64;
}

/* One instruction: tries what the text leaves open, the most likely first. */
static const char *encode(const char *name, ZydisMnemonic m, int lock, arg_t *a, int n, asm_t *out) {
    static const int guesses[] = { 0, 4, 8, 2, 1, 16, 32 };
    ZydisEncoderRequest q;
    ZydisDecodedInstruction in;
    ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
    int mem = -1, imm = -1, first = 0, size = 0, w = 0, shift = 0;
    size_t len = strlen(name);
    static const char *const shifts[] = { "shl", "shr", "sar", "rol", "ror", "rcl", "rcr" };
    for (int i = 0; i < 7; i++) shift |= !strcasecmp(name, shifts[i]);
    for (int i = 0; i < n; i++) {
        if (a[i].o.type == ZYDIS_OPERAND_TYPE_MEMORY) mem = i;
        if (a[i].o.type == ZYDIS_OPERAND_TYPE_IMMEDIATE) imm = i;
        if (general(&a[i]) && !(shift && i)) { w = bits(a[i].o.reg.value) / 8; if (!size) size = w; }
    }
    if (mem >= 0) {
        if (!a[mem].sized && (!strncasecmp(name, "movzx", 5) || !strncasecmp(name, "movsx", 5))) return "say how big it is, such as byte ptr [...]";
        if (!size || !strncasecmp(name, "cvt", 3) || !strncasecmp(name, "vcvt", 4)) size = len > 2 && !strcasecmp(name + len - 2, "sd") ? 8 : len > 2 && (!strcasecmp(name + len - 2, "ps") || !strcasecmp(name + len - 2, "pd")) ? 16 : 4;
        if ((name[0] | 32) == 'j' || !strcasecmp(name, "call")) size = 8;
        first = size;
        w = a[mem].sized ? a[mem].sized : 0;
    }
    int64_t given = imm >= 0 ? a[imm].o.imm.s : 0;
    for (int g = 0; g < 7; g++) {
        int s = mem < 0 || a[mem].sized ? 0 : g ? guesses[g] : first;
        if (g && !s) break;
        for (int k = 0; k < (imm >= 0 && !a[imm].aims ? 4 : 1); k++) {
            memset(&q, 0, sizeof q);
            q.machine_mode = ZYDIS_MACHINE_MODE_LONG_64;
            q.allowed_encodings = ZYDIS_ENCODABLE_ENCODING_LEGACY | ZYDIS_ENCODABLE_ENCODING_VEX;
            q.mnemonic = m;
            q.prefixes = lock ? ZYDIS_ATTRIB_HAS_LOCK : 0;
            q.operand_count = (ZyanU8)n;
            for (int i = 0; i < n; i++) q.operands[i] = a[i].o;
            if (s) q.operands[mem].mem.size = (ZyanU16)s;
            if (imm >= 0 && a[imm].aims) { q.branch_width = ZYDIS_BRANCH_WIDTH_32; q.operands[imm].imm.s = 0; }
            /* FFFFFFFF for 32 bits is -1 to the processor; the same for 16 and 8. */
            int to = s ? s : w;
            if (k == 1) { if (to != 4 || given != (int64_t)(uint32_t)given) continue; q.operands[imm].imm.s = (int32_t)given; }
            if (k == 2) { if (to != 2 || given != (int64_t)(uint16_t)given) continue; q.operands[imm].imm.s = (int16_t)given; }
            if (k == 3) { if (to != 1 || given != (int64_t)(uint8_t)given) continue; q.operands[imm].imm.s = (int8_t)given; }
            ZyanUSize got = sizeof out->b;
            if (!ZYAN_SUCCESS(ZydisEncoderEncodeInstruction(&q, out->b, &got))) continue;
            code_ready();
            if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, out->b, got, &in, op)) || in.length != got) continue;
            out->n = (int)got;
            out->fix = -1;
            if (mem >= 0 && a[mem].aims) out->fix = in.raw.disp.offset;
            else if (imm >= 0 && a[imm].aims) { if (!in.raw.imm[0].is_relative || in.raw.imm[0].size != 32) continue; out->fix = in.raw.imm[0].offset; }
            return NULL;
        }
    }
    return "there is no such form of this instruction";
}

int asm_text(int pid, const char *text, asm_t *out, char *err, size_t cap) {
    char l[256], aim[ASM_MAX][32];
    label_t *names = calloc(ASM_MAX, sizeof *names);
    int n = 0, labels = 0, line = 0, bad = !names;
    if (bad) snprintf(err, cap, "out of memory");
    while (!bad && *text) {
        size_t w = strcspn(text, "\r\n");
        line++;
        if (w >= sizeof l) { bad = fail(err, cap, line, "this line is too long", ""); break; }
        memcpy(l, text, w);
        l[w] = 0;
        text += w;
        if (*text == '\r') text++;
        if (*text == '\n') text++;
        char *c = strchr(l, ';'), *s;
        if (c) *c = 0;
        if ((c = strstr(l, "//"))) *c = 0;
        s = trim(l);
        if ((c = strchr(s, ':')) && strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == (size_t)(c - s)) {
            *c = 0;
            if (!*s || strlen(s) >= 32 || labels == ASM_MAX || !strcasecmp(s, "back") || !strcasecmp(s, "old") || reg_of(s)) { bad = fail(err, cap, line, "this can't be a label", s); break; }
            for (int i = 0; i < labels; i++) if (!strcasecmp(names[i].name, s)) bad = fail(err, cap, line, "this label is there twice", s);
            strcpy(names[labels].name, s);
            names[labels++].at = n;
            s = trim(c + 1);
        }
        if (bad || !*s) continue;
        if (n == ASM_MAX) { bad = fail(err, cap, line, "that is too long", ""); break; }
        asm_t *o = &out[n];
        memset(o, 0, sizeof *o);
        o->to = o->fix = -1;
        o->line = line;
        aim[n][0] = 0;
        if (!strcasecmp(s, "old") || !strcasecmp(s, "originalcode") || !strcasecmp(s, "original")) { o->old = 1; n++; continue; }
        char name[32], show[64];
        snprintf(show, sizeof show, "%s", s ? s : "");
        int lock = !strncasecmp(s, "lock", 4) && isspace((unsigned char)s[4]);
        if (lock) s = trim(s + 4);
        w = strcspn(s, " \t");
        if (w >= sizeof name) { bad = fail(err, cap, line, "there is no such instruction", s); break; }
        memcpy(name, s, w);
        name[w] = 0;
        s = trim(s + w);
        if (!strcasecmp(name, "db")) { /* bytes, for what can't be written otherwise */
            ZydisDecodedInstruction in;
            char *rest = s, *one;
            int ok = 1;
            while (ok && (one = strsep(&rest, " ,\t"))) { char *e; if (!*one) continue; unsigned long v = strtoul(one, &e, 16); ok = !*e && v < 256 && o->n < 15; if (ok) o->b[o->n++] = (uint8_t)v; }
            code_ready();
            if (!ok || !o->n || !ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, o->b, (ZyanUSize)o->n, &in)) || in.length != o->n) { bad = fail(err, cap, line, "after db there have to be the bytes of one instruction", show); break; }
            if (in.attributes & ZYDIS_ATTRIB_IS_RELATIVE) { bad = fail(err, cap, line, "bytes that hold a distance can't be used, as it isn't known yet where the code will be", show); break; }
            n++;
            continue;
        }
        ZydisMnemonic m = mnemonic_of(name);
        if (!m) { bad = fail(err, cap, line, "there is no such instruction", name); break; }
        int branch = (name[0] | 32) == 'j' || !strcasecmp(name, "call"), k = 0;
        arg_t a[5];
        const char *why = NULL;
        for (char *rest = s; *s && rest && !why;) {
            char *one = strsep(&rest, ",");
            why = k == 4 ? "there are too many operands" : operand(pid, one, branch, &a[k++]);
        }
        if (!why && k == 2 && !strcasecmp(name, "test") && a[1].o.type == ZYDIS_OPERAND_TYPE_MEMORY) { arg_t x = a[0]; a[0] = a[1]; a[1] = x; } /* only exists that way around */
        if (!why) why = encode(name, m, lock, a, k, o);
        if (why) { bad = fail(err, cap, line, why, show); break; }
        for (int i = 0; i < k; i++) if (a[i].aims) { o->target = a[i].target; strcpy(aim[n], a[i].label); }
        n++;
    }
    /* Now all labels are known. One that is called face comes before the address FACE. */
    for (int i = 0; !bad && i < n; i++) {
        if (!aim[i][0]) continue;
        if (!strcasecmp(aim[i], "back")) { out[i].to = n; continue; }
        for (int k = 0; k < labels; k++) if (!strcasecmp(names[k].name, aim[i])) out[i].to = names[k].at;
        if (out[i].to < 0 && !out[i].target) bad = fail(err, cap, out[i].line, "there is no such label", aim[i]);
    }
    free(names);
    if (!bad && !n) { snprintf(err, cap, "write some instructions"); bad = -1; }
    return bad ? -1 : n;
}

int asm_reach(int pid, uint64_t a, const asm_t *c, int n, char *err, size_t cap) {
    int count = 0, rc = 0;
    mod_t *m = mod_list(pid, &count);
    const mod_t *home = m ? mod_in(m, count, a) : NULL;
    for (int i = 0; i < n && !rc; i++) {
        if (c[i].old || c[i].fix < 0 || c[i].to >= 0) continue;
        if (!home || c[i].target < home->base || c[i].target >= home->base + home->size) { snprintf(err, cap, "line %d: only addresses in %.60s can be used here, as others lie somewhere else next time", c[i].line, home ? home->name : "the same module"); rc = -1; }
    }
    free(m);
    return rc;
}

int asm_at(int pid, uint64_t a, const char *text, uint8_t *out, int room, char *err, size_t cap) {
    asm_t i[ASM_MAX];
    int n = asm_text(pid, text, i, err, cap), at[ASM_MAX + 1], len[ASM_MAX], all = 0;
    if (n < 0 || asm_reach(pid, a, i, n, err, cap)) return -1;
    for (int k = 0; k < n; k++) {
        if (i[k].old) { snprintf(err, cap, "old only works in a hook"); return -1; }
        len[k] = i[k].fix >= 0 && (i[k].b[0] == 0xe9 || (i[k].b[0] == 0x0f && (i[k].b[1] & 0xf0) == 0x80)) ? 2 : i[k].n;
    }
    /* A jump over less than 128 bytes takes 2 instead of 5 or 6. Where that doesn't do, the rest moves, so look again. */
    for (int again = 1; again;) {
        again = 0;
        at[0] = 0;
        for (int k = 0; k < n; k++) at[k + 1] = at[k] + len[k];
        for (int k = 0; k < n; k++) {
            int64_t d = (int64_t)((i[k].to < 0 ? i[k].target : a + (uint64_t)at[i[k].to]) - (a + (uint64_t)at[k] + 2));
            if (len[k] != i[k].n && (d < -128 || d > 127)) { len[k] = i[k].n; again = 1; }
        }
        all = at[n];
    }
    if (all > room) { snprintf(err, cap, "that takes %d bytes, and there are only %d. Use a hook (Own code) instead", all, room); return -1; }
    for (int k = 0; k < n; k++) {
        uint64_t to = i[k].to < 0 ? i[k].target : a + (uint64_t)at[i[k].to];
        int64_t d = (int64_t)(to - (a + (uint64_t)at[k + 1]));
        uint8_t *b = out + at[k];
        if (len[k] != i[k].n) { b[0] = i[k].b[0] == 0xe9 ? 0xeb : (uint8_t)(0x70 | (i[k].b[1] & 15)); b[1] = (uint8_t)d; continue; }
        memcpy(b, i[k].b, (size_t)len[k]);
        if (i[k].fix < 0) continue;
        if (d > INT32_MAX || d < INT32_MIN) { snprintf(err, cap, "line %d: this address is too far away", i[k].line); return -1; }
        int32_t v = (int32_t)d;
        memcpy(b + i[k].fix, &v, 4);
    }
    return all;
}
