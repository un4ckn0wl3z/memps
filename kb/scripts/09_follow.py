"""บทที่ 9: จากค่า ไปหาฟังก์ชันที่เปลี่ยนมัน แบบอัตโนมัติ (ย่อมาจาก payload/buddy.c ของ memps)

   python 09_follow.py            stamina ของผู้เล่น
   python 09_follow.py +4DE0,C0,2F0,58

ทางของค่า: ที่อยู่คงที่ แล้วตามด้วย "อ่านพอยน์เตอร์ บวกระยะ" ทีละขั้น อย่างที่ memps แสดงเป็น [[eboot.bin+4DE0]+90]+3C8"""
import re, sys, importlib
from lab import *
who = importlib.import_module("03_who").who
WAY = (sys.argv[1] if len(sys.argv) > 1 else "+4DE0,90,3C8").split(",")
START, OFFS = number(WAY[0]), [int(x, 16) for x in WAY[1:]]
g = Game(); g.boot(); live = [g.u64(START)]                      # พอยน์เตอร์จริงในเกมตอนนี้ ใช้อ่านขนาดของ object
for o in OFFS[:-1]: live.append(g.u64(live[-1] + o))
R = {**{a: "rax rbx rcx rdx rsi rdi rbp rsp".split()[i] for i, r in enumerate("ax bx cx dx si di bp sp".split()) for a in (r, "e" + r, "r" + r)}, **{f"r{i}{x}": f"r{i}" for i in range(8, 16) for x in ("", "d", "w", "b")}}
ARGS = ("rdi", "rsi", "rdx", "rcx", "r8", "r9")

# สิ่งที่รู้เกี่ยวกับ register หนึ่งตัว: (ขั้นที่, ระยะ, step)
#   ขั้นที่ 1 = พอยน์เตอร์ที่อ่านจาก START, ขั้นที่ 2 = อ่านต่อจากนั้นอีกหนึ่งครั้ง …
#   step = "บวกจำนวนเต็มเท่าของเลขนี้ที่เราไม่รู้" เกิดจาก อันดับ * ขนาด
def meets(d, step, off): return d == off or (step >= 16 and (off - d) % step == 0)

known, gives, todo, writes, returns = {}, {}, [], {}, {}
def learn(f, arg, v):
    """ฟังก์ชัน f ได้รับสิ่งนี้เป็นอาร์กิวเมนต์"""
    if f in starts() and arg not in known.setdefault(f, {}): known[f][arg] = v; todo.append(f)

def read_function(f):
    regs, size = {a: v for a, v in known.get(f, {}).items()}, {}
    for i in body(f):
        ops, m = i.operands, i.mnemonic
        def where(o):                                             # operand ในหน่วยความจำ -> (ขั้น, ระยะ, step)
            b = i.reg_name(o.mem.base) if o.mem.base else ""
            if b == "rip": return (0, 0, 0) if i.address + i.size + o.mem.disp == START else None
            v = regs.get(R.get(b))
            return (v[0], v[1] + o.mem.disp, size.get(R.get(i.reg_name(o.mem.index)), 1) * o.mem.scale if o.mem.index else v[2]) if v else None
        if m in ("call", "jmp") and ops[0].type == 2 and (m == "call" or function_of(ops[0].imm) != f):
            to = ops[0].imm
            for a in ARGS:
                if a in regs and regs[a][0]: learn(to, a, regs[a]); gives.setdefault(f, {})[to] = i.address
            for r in ("rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11"): regs.pop(r, None); size.pop(r, None)
            if to in returns: regs["rax"] = returns[to]
            continue
        if m == "ret":
            if regs.get("rax", (0,))[0] and f not in returns:      # getter: ใครเรียกมันก็ได้ object นี้ไป
                returns[f] = regs["rax"]; todo.extend(q for _, q in who(f))
            continue
        if not ops: continue
        to = R.get(i.reg_name(ops[0].reg)) if ops[0].type == 1 else None
        mem = next((where(o) for o in ops if o.type == 3), None) if m != "lea" else None
        last = len(OFFS)
        if ops[0].type == 3 and mem and mem[0] == last and meets(mem[1], mem[2], OFFS[-1]) and m.startswith(("mov", "add", "sub", "inc", "dec")): writes.setdefault(f, i.address)
        new, nsize = None, None
        if m == "mov" and len(ops) > 1:
            if ops[1].type == 1: new, nsize = regs.get(R.get(i.reg_name(ops[1].reg))), size.get(R.get(i.reg_name(ops[1].reg)))
            elif mem and ops[1].type == 3 and ops[1].size == 8:
                k, d, step = mem
                if k < last and meets(d, step, OFFS[k - 1] if k else 0): new = (k + 1, 0, 0)
        elif m == "lea":
            new = where(ops[1]); b, x = i.reg_name(ops[1].mem.base), i.reg_name(ops[1].mem.index)
            if not new and b and b == x: nsize = size.get(R.get(b), 1) * (1 + ops[1].mem.scale)   # lea rdx, [rdx + rdx*4] คือ * 5
        elif m == "imul" and to:                                   # ขนาดของ object: เกมเก็บไว้เอง เราอ่านจากเกมจริง
            nsize = ops[2].imm if len(ops) > 2 else g.u32(live[mem[0] - 1] + mem[1]) if mem and mem[0] and mem[0] <= len(live) else 1
        elif m in ("shl", "sal") and to and ops[1].type == 2: nsize = size.get(to, 1) << ops[1].imm
        elif m in ("add", "sub") and to:
            v = regs.get(to); o = ops[1]
            if v and o.type == 2: new = (v[0], v[1] + (o.imm if m == "add" else -o.imm), v[2])
            elif v and o.type == 1: new = (v[0], v[1], size.get(R.get(i.reg_name(o.reg)), 1))
            elif o.type == 3 and mem and mem[0] < last and mem[0] and meets(mem[1], mem[2], OFFS[mem[0] - 1]): new = (mem[0] + 1, 0, size.get(to, 1))
            elif o.type == 1 and regs.get(R.get(i.reg_name(o.reg))): w = regs[R[i.reg_name(o.reg)]]; new = (w[0], w[1], size.get(to, 1))
        elif m in ("cmp", "test", "push", "ucomiss", "comiss") or to is None: continue
        if to:
            regs.pop(to, None); size.pop(to, None)
            if new: regs[to] = new
            if nsize: size[to] = nsize

# เริ่มจากทุกฟังก์ชันที่ใช้ที่อยู่คงที่ แล้วตาม object ไปเรื่อยๆ จนไม่มีอะไรใหม่
todo += [f for _, f in who(START)]
seen = 0
while todo and seen < 5000: read_function(todo.pop(0)); seen += 1
# ย้อนจากฟังก์ชันที่เขียนค่า กลับไปหาผู้เรียกที่ส่ง object เดียวกันมา
level = dict.fromkeys(writes, 0)
for n in range(1, 8):
    for f, to in gives.items():
        if f not in level and any(level.get(t, 99) == n - 1 for t in to): level[f] = n
helpers = {t for f in level for t in gives.get(f, {}) if t not in level and any(v[0] == len(OFFS) for v in known.get(t, {}).values())}     # ได้ object เดียวกันจากคนที่ไปถึงผู้เขียน
names = {int(a, 16): n for a, n in (l.split() for l in open(os.path.join(HERE, "..", "lab", "names.txt")))} if "--names" in sys.argv else {}
def uses_amount(f):
    """อ่าน xmm0 ก่อนเขียนทับ: รับเลขทศนิยมเข้ามา"""
    for i in body(f):
        if "xmm0" in i.op_str: return not (i.op_str.startswith("xmm0") and i.mnemonic in ("movss", "movaps", "xorps", "movd"))
print(f"{len(starts())} ฟังก์ชัน  อ่านละเอียด {seen} ครั้ง  เกี่ยวกับค่านี้ {len(level) + len(helpers)}\n")
for f in sorted([*level, *helpers], key=lambda f: (not known.get(f), not uses_amount(f), level.get(f, 1))):
    got = ", ".join(f"{a} = ขั้นที่ {v[0]} +{v[1]:X}" for a, v in known.get(f, {}).items()) or "หา object เอง"
    print(f"{place(f):7}{names.get(f, ''):16}", "เขียนค่านี้  " if f in writes else "ไปถึงใน " + str(level[f]) + " ขั้น" if f in level else "แก้ส่วนประกอบ", " รับเลขใน xmm0" if uses_amount(f) else "", " |", got)
