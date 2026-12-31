"""บทที่ 1: ไฟล์กับหน่วยความจำ   python 01_elf.py [ที่อยู่]"""
import sys
from lab import *
print("ฐาน (base):", hex(BASE), "  เริ่มรันที่:", hex(ENTRY), "\n")
print("  va ในหน่วยความจำ     offset ในไฟล์   ขนาดในไฟล์   ในหน่วยความจำ  สิทธิ์")
for va, off, size, memory, flags in SEGMENTS: print(f"  {va:#x}..{va + memory:#x}   {off:#8x}     {size:#8x}     {memory:#8x}      {flags}", "<- โค้ด" if "x" in flags else "<- ตัวแปร" if "w" in flags else "")
for a in sys.argv[1:]:
    va = number(a); o = offset(va)
    print(f"\n{place(va)} = va {va:#x}", f"= ไฟล์ตำแหน่ง {o:#x}: {DATA[o:o + 16].hex(' ')}" if o is not None else "ไม่มีในไฟล์: เป็นตัวแปรที่เกมเติมค่าตอนรัน")
