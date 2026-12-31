"""บทที่ 7: เลือดจริงถูกเข้ารหัส: อ่านสูตรจากโค้ด แล้วพิสูจน์กับของจริง"""
from lab import *
g = Game(); g.boot()
rol = lambda v, n: ((v << (n & 31)) | (v >> (32 - (n & 31)))) & 0xFFFFFFFF if n & 31 else v
as_float = lambda u: struct.unpack("<f", struct.pack("<I", u))[0]
as_bits = lambda f: struct.unpack("<I", struct.pack("<f", f))[0]
# แปลจาก assembly ของ +1050 (ดูบทเรียน)
def show_bar(data, key): return as_float(~rol(data ^ rol(key, 7), 32 - ((key & 15) + 3)) & 0xFFFFFFFF)
def hide_bar(value, key): return rol(~as_bits(value) & 0xFFFFFFFF, (key & 15) + 3) ^ rol(key, 7)

player = g.u64(number("+4DE8")); index = g.u32(player + 0x9C) & 0x1FFFF
slot = g.u16(g.u64(number("+4DD0")) + (index * 16 + 5) * 2); parts = g.u64(number("+4DE0"))
box = g.u64(g.u64(parts + 5 * 16) + slot * g.u64(parts + 5 * 16 + 8) + 0x20)
def bars():
    a = g.u64(box + 8)
    return [(a + i * 0x44, g.u32(a + i * 0x44 + 4), g.u32(a + i * 0x44 + 8)) for i in range(g.u32(box + 4))]
for keys in ("", "hh"):
    if keys: g.send(keys); print("\nโดนยิง 2 ครั้ง")
    for a, data, key in bars(): print(f"  ขีดที่ {a:#x}: เก็บเป็น {data:08x} กุญแจ {key:08x} -> {show_bar(data, key):g}")
    print(f"  รวม {sum(show_bar(d, k) for _, d, k in bars()):g}   สำเนาที่ +50 = {g.f32(box + 0x50):g}")
print("\nแก้แค่สำเนาเป็น 999:"); g.put(box + 0x50, "f", 999); print("  หน้าจอ:", g.send("r").splitlines()[0]); g.send("m"); print("  พอกินยา เกมรวมใหม่จากขีด:", g.f32(box + 0x50))
print("แก้ที่ขีดจริง: ทุกขีดเป็น 40")
for a, _, key in bars(): g.put(a + 4, "I", hide_bar(40, key))
g.send("h"); print("  โดนยิงอีกครั้ง:", g.f32(box + 0x50), "(120 - 9)")
