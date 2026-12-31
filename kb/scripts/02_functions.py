"""บทที่ 2: หาขอบเขตฟังก์ชัน และอ่าน assembly   python 02_functions.py [ที่อยู่ของฟังก์ชัน]"""
import sys
from lab import *
s = starts()
if len(sys.argv) == 1:
    print(len(s), "ฟังก์ชัน")
    for f in s: print(f"{place(f):7} {len(body(f)):4} คำสั่ง   {'; '.join((i.mnemonic + ' ' + i.op_str).strip() for i in body(f)[:3])[:90]}")
for a in sys.argv[1:]:
    va = number(a); f = function_of(va)
    print(f"== ฟังก์ชัน {place(f)}")
    for i in body(f): print("->" if i.address == va and va != f else "  ", place(i.address).ljust(7), f"{i.mnemonic:9} {i.op_str}")
