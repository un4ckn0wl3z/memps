"""บทที่ 10: กับดักของ Unicorn: คำสั่ง AVX บางตัวได้คำตอบผิดโดยไม่มี error

โค้ดของเกม PS5 เป็น AVX แทบทั้งหมด (vsubss, vmaxss, …) ก่อนเชื่อผลจากการจำลอง ให้ถามมันด้วยเลขที่รู้คำตอบก่อน"""
import struct, unicorn, unicorn.x86_const as x
from lab import md
CASES = [("c5fa58c1", 1.5, 2.25, 3.75), ("c5f25cc0", 1.5, 2.25, 0.75), ("c5fa5cc1", 1.5, 2.25, -0.75), ("c5fa5fc1", 1.5, 2.25, 2.25), ("c5f25ec0", 1.5, 3.0, 2.0)]
bits = lambda v: struct.unpack("<I", struct.pack("<f", v))[0]
wrong = 0
print("Unicorn", unicorn.__version__)
for code, a, b, want in CASES:
    uc = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_64); uc.mem_map(0x1000, 0x1000); uc.mem_write(0x1000, bytes.fromhex(code))
    uc.reg_write(x.UC_X86_REG_XMM0, bits(a)); uc.reg_write(x.UC_X86_REG_XMM1, bits(b))
    i = next(md.disasm(bytes.fromhex(code), 0x1000))
    try: uc.emu_start(0x1000, 0x1000 + len(code) // 2); got = struct.unpack("<f", struct.pack("<I", uc.reg_read(x.UC_X86_REG_XMM0) & 0xFFFFFFFF))[0]
    except unicorn.UcError as e: got = e
    ok = got == want; wrong += not ok
    print("ถูก" if ok else "ผิด", f" {i.mnemonic} {i.op_str:18} xmm0={a} xmm1={b}  ได้ {got}  ต้องได้ {want}")
print("\nใช้ Unicorn กับโค้ด AVX ไม่ได้ ให้รันตรงๆ ด้วย native.c แทน" if wrong else "\nเวอร์ชันนี้ผ่านทุกข้อที่ลอง")
