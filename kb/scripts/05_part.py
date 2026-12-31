"""บทที่ 5: หา stamina ของผู้เล่นด้วยการอ่านโค้ด ไม่ต้องสแกน

ทำตามคำสั่งในฟังก์ชัน getter ทีละบรรทัด แต่อ่านตารางจากเกมที่กำลังรัน"""
from lab import *
g = Game(); g.boot()
#            ได้มาจาก           python 03_who.py ... และ 02_functions.py (ดูบทเรียน)
PLAYER, SLOTS, PARTS, KINDS = (number(x) for x in ("+4DE8", "+4DD0", "+4DE0", "+4DD8"))
player = g.u64(PLAYER);            print(f"ผู้เล่นอยู่ที่ {player:#x}")
handle = g.u32(player + 0x9C);     print(f"handle = {handle:#x}  -> อันดับ {handle & 0x1FFFF}")
kinds = g.u32(KINDS)
def part(kind):
    slot = g.u16(g.u64(SLOTS) + ((handle & 0x1FFFF) * kinds + kind) * 2)
    base, size = g.u64(g.u64(PARTS) + kind * 16), g.u64(g.u64(PARTS) + kind * 16 + 8)
    print(f"  ชนิด {kind}: ช่องที่ {slot}, รายการเริ่มที่ {base:#x}, ชิ้นละ {size:#x} -> {base + slot * size:#x}")
    return base + slot * size
s = part(9)
assert g.u64(s + 8) == player, "ช่อง +8 ต้องชี้กลับมาที่ผู้เล่น"
print(f"stamina = {g.f32(s + 0x68)} จาก {g.f32(s + 0x60)}   (เจ้าของตรงกับผู้เล่น)")
f = part(12); ability = g.u64(f + 0x70)
print(f"focus   = {g.f32(ability + 0x58)} จาก {g.f32(ability + 0x50)}")
print("\nวิ่ง 2 ครั้ง ใช้ focus 1 ครั้ง:"); g.send("rrf")
print(f"stamina = {g.f32(s + 0x68)}   focus = {g.f32(ability + 0x58)}")
