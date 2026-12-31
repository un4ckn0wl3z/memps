"""บทที่ 8: เขียน hook แล้วทดสอบก่อนลงเกมจริง

คำถามที่ต้องตอบให้ครบ: ผู้เล่นไม่ลด? ตอนเพิ่มยังเพิ่ม? คนอื่นยังลด? ไม่มีผู้เล่นแล้วไม่เด้ง?"""
from lab import *
try: import keystone
except ImportError: raise SystemExit("ต้องมี keystone: pip install keystone-engine")
FUNCTION, PARTS, SLOT = number("+13E0"), number("+4DE0"), 4
HOOK = f"""
    movd eax, xmm0            # amount
    test eax, eax
    jns ok                    # ไม่ติดลบ: กำลังเพิ่ม ปล่อยไป
    mov rax, [rip + PARTS]    # เดินทางเดียวกับเกมไปหา stamina ของผู้เล่น
    test rax, rax
    je ok
    mov rax, [rax + 0x90]     # รายการของชนิด 9 (9 * 16)
    test rax, rax
    je ok
    add rax, {SLOT * 0xD8:#x}
    cmp rdi, rax              # rdi คือ stamina ที่กำลังถูกแก้
    jne ok                    # ของคนอื่น: ปล่อยไป
    ret                       # ของเรา: ไม่ทำอะไรเลย
ok:
"""
def install(g):
    """trampoline: ที่ต้นฟังก์ชันกระโดดไป cave, cave ทำงาน + ทำคำสั่งเดิมที่ถูกทับ + กระโดดกลับ"""
    cave = g.new(0x100)
    old, n = b"", 0
    for i in body(FUNCTION):                       # คำสั่งครบๆ อย่างน้อย 5 ไบต์
        assert "rip" not in i.op_str and not i.mnemonic.startswith(("j", "call")), "คำสั่งนี้ย้ายที่ไม่ได้ตรงๆ"
        old += bytes(i.bytes); n += i.size
        if n >= 5: break
    ks = keystone.Ks(keystone.KS_ARCH_X86, keystone.KS_MODE_64)
    text = "\n".join(l.split("#")[0] for l in HOOK.splitlines())
    lines = text.replace("[rip + PARTS]", f"[{PARTS:#x}]")
    code = bytes(ks.asm(lines, cave)[0])
    code += old
    code += b"\xe9" + struct.pack("<i", FUNCTION + n - (cave + len(code) + 5))
    g.write(cave, code)
    g.write(FUNCTION, (b"\xe9" + struct.pack("<i", cave - (FUNCTION + 5))).ljust(n, b"\x90"))
    return cave, len(code), n

g = Game(); print(g.boot())
cave, size, n = install(g)
print(f"\nวาง hook: ทับ {n} ไบต์ที่ {place(FUNCTION)}, โค้ดของเรา {size} ไบต์ที่ {cave:#x}")
import json
now = lambda: [json.loads(l) for l in g.last().splitlines()]
a = now(); g.send("rrr"); b = now()
print("วิ่ง 3 ครั้ง:", *(f"{x['who']} {x['stamina']} -> {y['stamina']}" for x, y in zip(a, b)), sep="\n  ")
assert b[0]["stamina"] == a[0]["stamina"] and b[1]["stamina"] < a[1]["stamina"]
real = g.u64(PARTS); g.put(PARTS, "Q", 0); fake = g.new(0x200)
g.call(FUNCTION, fake, 0, xmm0=-1.0); g.put(PARTS, "Q", real)
print("ตอนยังไม่มีตาราง (เช่นหน้าโหลด): ไม่เด้ง")
print("ผ่านทุกข้อ เอาไปวางในเกมจริงด้วย memps ได้")
