#!/usr/bin/env python3
"""payload/asm.c against the GNU assembler: what both take has to come out as the same instruction."""
import itertools, os, random, re, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__)); PAY = os.path.join(HERE, "..", "payload"); TMP = tempfile.mkdtemp()
MAIN = r'''
#include "asm.h"
#include "code.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
ZydisDecoder decoder;
void code_ready(void) { ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64); }
/* One text a paragraph, ended by a line with a dot. */
int main(void) {
    static char t[70000], l[4096], e[400]; uint8_t b[600]; t[0] = 0;
    while (fgets(l, sizeof l, stdin)) {
        if (strcmp(l, ".\n")) { strcat(t, l); continue; }
        int n = asm_at(1, 0x500000, t, b, sizeof b, e, sizeof e);
        if (n < 0) printf("! %s", e);
        for (int i = 0; i < n; i++) printf("%02x", b[i]);
        printf("\n"); t[0] = 0;
    }
    return 0;
}
mod_t *mod_list(int pid, int *n) { mod_t *m = calloc(1, sizeof *m); (void)pid; strcpy(m->name, "eboot.bin"); m->base = 0x400000; m->size = 0x40000000; *n = 1; return m; }
uint64_t mod_base(int pid, const char *name) { (void)pid; return strcmp(name, "eboot.bin") ? 0 : 0x400000; }
const mod_t *mod_in(const mod_t *m, int n, uint64_t a) { return n && a >= m->base && a < m->base + m->size ? m : NULL; }
'''
def build():
    # addr_parse and what it needs, as it is in mod.c
    mod = open(os.path.join(PAY, "mod.c")).read(); hexfn = mod[mod.index("static int hex("):]; hexfn = hexfn[:hexfn.index("\n}\n") + 3]
    parse = mod[mod.index("int addr_parse("):]; parse = parse[:parse.index("\n}\n") + 3]
    with open(os.path.join(TMP, "main.c"), "w") as f: f.write("#include <ctype.h>\n" + MAIN + hexfn + parse)
    z = ["-DZYDIS_STATIC_BUILD", "-DZYCORE_STATIC_BUILD", "-DZYAN_NO_LIBC", "-isystem", PAY + "/zydis/include", "-isystem", PAY + "/zydis/dependencies/zycore/include"]
    objs = [os.path.join(PAY, "build-host", o) for o in os.listdir(os.path.join(PAY, "build-host")) if o.endswith(".o") and o != "menu.o"]
    subprocess.run(["gcc", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-DAPP_VERSION=\"0\"", *z, "-I" + PAY, TMP + "/main.c", PAY + "/asm.c", *objs, "-o", TMP + "/asm"], check=True)
def ours(texts):
    r = subprocess.run([TMP + "/asm"], input="".join(t + "\n.\n" for t in texts), text=True, errors="replace", capture_output=True)
    if r.returncode or r.stderr: print(r.stderr[:3000]); sys.exit(1)
    return r.stdout.splitlines()
def dis(blobs):
    """Each as its own function of 64 bytes, disassembled."""
    with open(TMP + "/b", "wb") as f: f.write(b"".join(b.ljust(64, b"\x90") for b in blobs))
    o = subprocess.run(["objdump", "-D", "-b", "binary", "-m", "i386:x86-64", "-M", "intel", "--no-show-raw-insn", TMP + "/b"], text=True, capture_output=True, check=True).stdout
    out = [[] for _ in blobs]
    for l in o.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\s+(.*)", l)
        if m: a = int(m[1], 16); out[a // 64].append((a % 64, re.sub(r"\s+", " ", m[2]).strip()))
    return [[t for a, t in x if a < max(1, len(b))] for x, b in zip(out, blobs)]
def gnu(lines):
    """Bytes per line, None where as doesn't take it."""
    ok = list(range(len(lines))); 
    while True:
        with open(TMP + "/g.s", "w") as f: f.write(".intel_syntax noprefix\n" + "".join(".balign 64\n%s\n" % lines[i] for i in ok))
        r = subprocess.run(["as", "-o", TMP + "/g.o", TMP + "/g.s"], text=True, capture_output=True)
        bad = {(int(x) - 3) // 2 for x in re.findall(r"g\.s:(\d+): Error", r.stderr)}
        if not bad: break
        ok = [i for k, i in enumerate(ok) if k not in bad]
    subprocess.run(["objcopy", "-O", "binary", "-j", ".text", TMP + "/g.o", TMP + "/g.b"], check=True); b = open(TMP + "/g.b", "rb").read(); out = [None] * len(lines)
    for k, i in enumerate(ok): out[i] = b[k * 64:k * 64 + 64]
    return out

R = {1: "al cl dl bl sil dil r8b r9b r13b r15b".split(), 2: "ax cx bx si r8w r12w".split(), 4: "eax ecx edx ebx esp ebp esi edi r8d r10d r12d r13d r15d".split(), 8: "rax rcx rdx rbx rsp rbp rsi rdi r8 r11 r12 r13 r14".split()}
P = {1: "byte", 2: "word", 4: "dword", 8: "qword", 16: "xmmword"}
M = ["[rax]", "[rcx+0xC]", "[rsp+0x20]", "[rbp-0x8]", "[r13]", "[r12+0x10]", "[rax+rcx*4+0xC]", "[r13+r15*4+0xC]", "[rdx+rbx]", "[rsi*8+0x100]", "[rbp+r12*2-0x80]", "[rdi+0x12345678]", "[0x1000+rax]", "[rcx+rsp]"]
def cases():
    for op in "mov add sub cmp and or xor adc sbb test".split():
        for s in R:
            for a, b in ((random.choice(R[s]), random.choice(R[s])) for _ in range(4)): yield f"{op} {a}, {b}"
            for m in random.sample(M, 4): yield f"{op} {random.choice(R[s])}, {m}"; yield f"{op} {m}, {random.choice(R[s])}"
            for v in (x for x in (0, 1, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, -1, -0x80, -0x81, -0x8000) if -(1 << 8 * s - 1) <= x < 1 << 8 * s): # as cuts off what doesn't fit
                v = hex(v); yield f"{op} {random.choice(R[s])}, {v}"; yield f"{op} {P[s]} ptr {random.choice(M)}, {v}"
    for op in "inc dec neg not mul imul div idiv push pop".split():
        for s in R: yield f"{op} {random.choice(R[s])}"; yield f"{op} {P[s]} ptr {random.choice(M)}"
    for op in "shl shr sar rol ror sal".split():
        for s in R:
            for n in ("cl", "1", "0x3"): yield f"{op} {random.choice(R[s])}, {n}"; yield f"{op} {P[s]} ptr {random.choice(M)}, {n}"
    for a, b, c in itertools.product((2, 4, 8), (1, 2), ("movzx", "movsx")): yield f"{c} {random.choice(R[a])}, {random.choice(R[b])}"; yield f"{c} {random.choice(R[a])}, {P[b]} ptr {random.choice(M)}"
    for c in "e ne z nz l le g ge a ae b be s ns nge ng nle nl na c nc p np pe po o no nae nb nbe".split():
        yield f"set{c} {random.choice(R[1])}"; yield f"set{c} byte ptr {random.choice(M)}"; yield f"cmov{c} {random.choice(R[4])}, {random.choice(R[4])}"; yield f"cmov{c} {random.choice(R[8])}, {random.choice(M)}"
    for op in "movss addss subss mulss divss minss maxss ucomiss comiss sqrtss movsd addsd mulsd comisd ucomisd minsd maxsd".split():
        yield f"{op} xmm1, xmm9"; yield f"{op} xmm12, {random.choice(M)}"
        yield f"{op} xmm0, {'q' if op.endswith('sd') or op.endswith('isd') else 'd'}word ptr {random.choice(M)}"
        if op.startswith("mov"): yield f"{op} {random.choice(M)}, xmm3"
    for op in "addss subss mulss divss minss maxss addsd mulsd minsd maxsd".split(): yield f"v{op} xmm1, xmm9, xmm2"; yield f"v{op} xmm1, xmm9, {random.choice(M)}"
    for op in "movaps movups addps mulps xorps andps pxor movdqa movdqu paddd shufps".split():
        e = ", 0x1b" if op == "shufps" else ""; yield f"{op} xmm1, xmm9{e}"; yield f"{op} xmm12, xmmword ptr {random.choice(M)}{e}"; yield f"{op} xmm12, {random.choice(M)}{e}"
    for m in M: yield f"vmovss {m}, xmm1"; yield f"vmovss xmm1, {m}"; yield f"vcomiss xmm1, {m}"; yield f"vmovsd {m}, xmm1"; yield f"vmovups {m}, xmm1"; yield f"lea rax, {m}"; yield f"lea ecx, {m}"; yield f"lock inc dword ptr {m}"; yield f"lock xadd {m}, ecx"; yield f"xchg {m}, rdx"
    yield from ("cvtsi2ss xmm1, eax", "cvtsi2ss xmm1, rax", "cvtsi2ss xmm1, dword ptr [rax]", "cvttss2si eax, xmm1", "cvttss2si eax, [rcx]", "cvtss2sd xmm1, [rax]", "cvtsd2ss xmm1, [rax]", "cvtss2sd xmm1, xmm2", "vcvtsi2ss xmm1, xmm2, eax", "movd xmm1, eax", "movd eax, xmm1", "movd xmm1, [rax]", "movq xmm1, rax", "movq rax, xmm1", "movq xmm1, qword ptr [rax]", "vmovd xmm1, eax",
        "nop", "ret", "ret 0x8", "cdq", "cqo", "cdqe", "leave", "ud2", "int3", "pushfq", "popfq", "mfence", "lfence", "syscall", "cpuid", "rdtsc", "imul eax, ecx", "imul eax, [rcx+0x4]", "imul eax, ecx, 0x64", "imul rax, rcx, 0x12345", "imul eax, dword ptr [rcx], -0x3", "movabs rax, 0x123456789abcdef0", "mov rax, 0x123456789abcdef0", "mov rax, 0xffffffffffffffff", "mov rax, 0xffffffff80000000", "mov rax, 0xffffffff", "movsxd rax, ecx", "movsxd rax, dword ptr [rcx]", "bt eax, 0x3", "bts dword ptr [rax], 0x3", "popcnt eax, ecx", "bsf eax, ecx", "tzcnt eax, ecx", "andn eax, ecx, edx", "push 0x12345", "push 0x5", "push -0x1", "jmp rax", "jmp qword ptr [rax+0x8]", "call rax", "call qword ptr [rax+0x8]", "xadd [rax], ecx", "cmpxchg [rax], ecx", "movbe eax, [rcx]", "roundss xmm1, xmm2, 0x1", "pshufd xmm1, xmm2, 0x1b", "insertps xmm1, xmm2, 0x10", "extractps eax, xmm1, 0x2", "vfmadd213ss xmm1, xmm2, [rax]", "xchg eax, ecx", "test byte ptr [rax], 0x80", "bswap eax", "shld eax, ecx, 0x3")
def norm(t):
    t = re.sub(r"\b(DWORD|QWORD|WORD|BYTE|XMMWORD|YMMWORD) PTR ", "", t); t = re.sub(r"\*1\b", "", t)
    m = re.fullmatch(r"(test|xchg) (.+),(.+)", t)
    if m: t = m[1] + " " + ",".join(sorted((m[2], m[3])))
    t = re.sub(r"\[(\w+)\+(\w+)\]", lambda m: "[" + "+".join(sorted(m.groups())) + "]", t)
    return t

random.seed(7); bad = 0
def fail(*a):
    global bad; bad += 1; print("FAILED", *a)
build()
C = list(dict.fromkeys(cases())); mine = ours(C); theirs = gnu(C)
keep = [i for i in range(len(C)) if mine[i][:1] != "!" and theirs[i]]
da = dis([bytes.fromhex(mine[i]) for i in keep]); db = dis([theirs[i] for i in keep]); same = 0
for i, a, b in zip(keep, da, db):
    x, y = " ".join(a), b[0]
    size = lambda t: re.findall(r"\b(DWORD|QWORD|WORD|BYTE|XMMWORD|YMMWORD) PTR ", t)
    if norm(x) == norm(y) and size(x) == size(y): same += 1; continue
    fail(repr(C[i]), "is", x, "and not", y)
for i in range(len(C)):
    if theirs[i] and mine[i][:1] == "!": fail(repr(C[i]), "isn't taken:", mine[i])
    if not theirs[i] and mine[i][:1] != "!" and "-v" in sys.argv: print("only ours:", C[i], mine[i])
print(len(C), "instructions,", same, "the same,", sum(t is None for t in theirs), "that as doesn't take")

def is_(text, want):
    got = ours([text])[0]
    if want.startswith("!"): ok = got.startswith("!") and want[1:].strip() in got
    else: ok = got == want.replace(" ", "")
    if not ok: fail(repr(text), "is", got, "and not", want)
is_("a: dec ecx\njnz a", "ff c9 75 fc")
is_("jmp back\nnop\n", "eb 01 90")
is_("je x\n" + "db 0f 1f 84 00 00 00 00 00\n" * 16 + "x: ret", "0f 84 80 00 00 00" + "0f1f840000000000" * 16 + "c3")
is_("x:\n" + "db 0f 1f 84 00 00 00 00 00\n" * 16 + "jne x", "0f1f840000000000" * 16 + "0f 85 7a ff ff ff")
is_("jmp eboot.bin+200000", "e9 fb ff 0f 00")
is_("call eboot.bin+200000", "e8 fb ff 0f 00"); is_("jmp 500010", "eb 0e"); is_("jl eboot.bin+200000", "0f 8c fa ff 0f 00")
is_("inc dword ptr [eboot.bin+200000]", "ff 05 fa ff 0f 00"); is_("mov dword ptr [600000], 5", "c7 05 f6 ff 0f 00 05 00 00 00")
is_("lea rax, [eboot.bin+200000]", "48 8d 05 f9 ff 0f 00"); is_("vmovss xmm1, [eboot.bin+200000]", "c5 fa 10 0d f8 ff 0f 00"); is_("jmp qword ptr [eboot.bin+200000]", "ff 25 fa ff 0f 00"); is_("jmp [rax]", "ff 20")
is_("mov ecx, #100 ; a hundred", "b9 64 00 00 00"); is_("MOV ECX, 100 // hex", "b9 00 01 00 00"); is_("mov eax, (float)1.5", "b8 00 00 c0 3f"); is_("mov [rax], (float)100", "c7 00 00 00 c8 42"); is_("mov [rax+C], 5", "c7 40 0c 05 00 00 00")
is_("db 90", "90"); is_("face: jmp face", "eb fe"); is_("mov [rcx], al", "88 01")
is_("db 90 90", "! line 1"); is_("db eb 00", "! distance"); is_("db", "! line 1"); is_("", "! write some"); is_("nop\n\nbla eax", "! line 3"); is_("mov eax", "! no such form"); is_("mov eax, zz", "! can't be read"); is_("mov eax, 100000000", "! no such form")
is_("jmp nowhere", "! no such label"); is_("a:\na:\nnop", "! twice"); is_("rax: nop", "! can't be a label"); is_("back: nop", "! can't be a label"); is_("movzx eax, [rcx]", "! how big"); is_("mov eax, [rax", "! ]"); is_("mov eax, []", "! nothing"); is_("mov eax, [rax*3]", "! 1, 2, 4"); is_("mov eax, [rax+rbx+rcx]", "! too many"); is_("mov eax, [rax-rbx]", "! taken away")
is_("mov eax, [other.prx+10]", "! can't be read"); is_("jmp 880000000", "! only addresses in eboot.bin"); is_("mov eax, [880000000]", "! only addresses in eboot.bin"); is_("old", "! only works in a hook"); is_("mov eax, [rax+100000000]", "! too big"); is_("nop\n" * 129, "! too long"); is_("mov eax, " + "1" * 300, "! too long"); is_("mov eax, [rip+10]", "! rip"); is_("mov eax,,ecx", "! "); is_("mov eax,", "! "); is_("mov ,eax", "! "); is_("jmp", "! "); is_("lock mov eax, ecx", "! no such form"); is_("mov eax, [rax+]", "! can't be read"); is_("lock", "! "); is_("add byte ptr, 5", "! ")
eight = "db 0f 1f 84 00 00 00 00 00\n"
is_("x:\n" + eight * 15 + "db 0f 1f 44 00 00\nnop\njne x", "0f1f840000000000" * 15 + "0f1f440000 90 75 80"); is_("x:\n" + eight * 15 + "db 0f 1f 80 00 00 00 00\njne x", "0f1f840000000000" * 15 + "0f1f8000000000 0f 85 7b ff ff ff")
# whatever is typed, it must not fall over
words = ["mov", "eax", "[", "]", "+", "-", "*", "4", "rax", ",", " ", "ptr", "dword", "jmp", "a", ":", "\n", ";", "lock", "db", "ff", "#", "(float)", "eboot.bin", "old", "back", "0x", "rsp", "xmm1", "vaddss", "call", "\t", "é"]
ours([re.sub(r"(^|\n)\.(?=\n|$)", "", "".join(random.choice(words) for _ in range(random.randint(1, 40)))) for _ in range(20000)])
print(bad, "failed"); sys.exit(bad > 0)
