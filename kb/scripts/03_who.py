"""บทที่ 3: ใครใช้ที่นี่ (xref)   python 03_who.py <ที่อยู่ของฟังก์ชันหรือตัวแปร>

ค้นจากไบต์ตรงๆ ไม่ถอดรหัสทั้งไฟล์ จึงเร็วแม้โค้ดเป็นร้อย MB:
ทุกตำแหน่ง p ที่มีเลข 4 ไบต์ d ซึ่ง p + 4 + d (+ ส่วนท้ายของคำสั่ง) = เป้าหมาย คือผู้ต้องสงสัย แล้วค่อยถอดรหัสยืนยัน"""
import sys
from lab import *
def candidates(target):
    va, off, size, _, _ = CODE
    try:  # มี numpy ใช้ numpy: เร็วกว่ากันเป็นร้อยเท่ากับไฟล์ใหญ่
        import numpy as np
        b = np.frombuffer(DATA, np.uint8, size, off); d = b[:-3].astype(np.uint32) | b[1:-2].astype(np.uint32) << 8 | b[2:-1].astype(np.uint32) << 16 | b[3:].astype(np.uint32) << 24
        at = np.arange(len(d), dtype=np.int64) + va + 4 + d.astype(np.int32)
        return sorted({int(p) + va for tail in (0, 1, 2, 4) for p in np.flatnonzero(at + tail == target)})
    except ImportError:
        return [va + p for p in range(size - 4) for tail in (0, 1, 2, 4) if va + p + 4 + tail + struct.unpack_from("<i", DATA, off + p)[0] == target]
def who(target):
    """[(คำสั่ง, ฟังก์ชันที่มันอยู่)] ของทุกคำสั่งที่อ้างถึง target"""
    out = []
    for p in candidates(target):
        f = function_of(p)
        if f is None: continue
        i = next((i for i in body(f) if i.address <= p < i.address + i.size), None)
        if i and (f"{target:#x}" in i.op_str or f"rip + {target - i.address - i.size:#x}" in i.op_str): out.append((i, f))
    return out
if __name__ == "__main__":
    for a in sys.argv[1:]:
        t = number(a); r = who(t)
        print(f"== {place(t)}: {len(r)} ที่")
        for i, f in r: print(f"   ในฟังก์ชัน {place(f):7} ที่ {place(i.address):7} {i.mnemonic} {i.op_str}")
