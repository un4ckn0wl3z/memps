"""บทที่ 6: เอาโค้ดของเราเข้าไปอยู่ในเกม โดยไม่ใช้ debugger และไม่ให้เกมโหลดไฟล์

เกมจำลองจิ๋วใน Unicorn: ถามจอยผ่าน pointer ในข้อมูลของตัวเองทุกเฟรม เหมือนเกมจริง
กติกา: "memps" ในสคริปต์นี้อ่านกับเขียนหน่วยความจำของเกมได้เท่านั้น ห้ามแตะ register และห้ามสั่ง CPU"""
import struct
from unicorn import *
from unicorn.x86_const import *
try: import keystone
except ImportError: raise SystemExit("ต้องมี keystone: pip install keystone-engine")
asm = lambda text, at=0: bytes(keystone.Ks(keystone.KS_ARCH_X86, keystone.KS_MODE_64).asm(text, at)[0])
CODE, DATA, SYSTEM, HEAP, STACK = 0x10000, 0x20000, 0x30000, 0x50000, 0x80000
SLOT, BUTTONS, BOX, CAVE = DATA + 0x100, DATA + 0x200, DATA + 0xF00, CODE + 0xF00
PAD, MMAP = SYSTEM, SYSTEM + 0x100

# ---------- เกมกับระบบ (ของที่มีอยู่แล้ว เราไม่ได้เขียน) ----------
u = Uc(UC_ARCH_X86, UC_MODE_64)
u.mem_map(CODE, 0x1000, UC_PROT_READ | UC_PROT_EXEC); u.mem_map(DATA, 0x1000); u.mem_map(SYSTEM, 0x1000); u.mem_map(STACK, 0x10000)
u.mem_write(CODE, asm(f"mov rdi, 1; mov rsi, {BUTTONS:#x}; call qword ptr [{SLOT:#x}]; ret", CODE))   # หนึ่งเฟรม: ถามจอย
u.mem_write(PAD, asm("mov dword ptr [rsi], 0x4000; xor eax, eax; ret", PAD))                          # ระบบตอบว่ากด X
u.mem_write(MMAP, asm("syscall; ret", MMAP)); u.mem_write(SLOT, struct.pack("<Q", PAD))               # ระบบเติม pointer ให้ตอนเปิดเกม
def kernel(u, _):                                                                                     # mmap: ได้หน่วยความจำ แต่รันไม่ได้
    u.mem_map(HEAP, 0x1000, UC_PROT_READ | UC_PROT_WRITE); u.reg_write(UC_X86_REG_RAX, HEAP); u.reg_write(UC_X86_REG_RCX, u.reg_read(UC_X86_REG_RIP))
u.hook_add(UC_HOOK_INSN, kernel, None, 1, 0, UC_X86_INS_SYSCALL)
def frame():
    u.reg_write(UC_X86_REG_RSP, STACK + 0xF000); u.mem_write(STACK + 0xF000, struct.pack("<Q", CODE + 0x800))
    u.emu_start(CODE, CODE + 0x800, count=1000)

# ---------- memps: อ่านกับเขียนเท่านั้น ----------
get = lambda a: struct.unpack("<Q", u.mem_read(a, 8))[0]
def put(a, *v): u.mem_write(a, struct.pack(f"<{len(v)}Q", *v))
STATE, COUNT, NEXT, FN, ARG, RESULT = (BOX + 8 * i for i in (0, 1, 2, 3, 4, 7))                       # กล่องฝากข้อความ
GATE = f"""
    movabs r11, {BOX:#x}
    inc  qword ptr [r11 + 8]          # นับว่าเกมผ่านมากี่ครั้ง
    cmp  qword ptr [r11], 1           # มีงานฝากไว้ไหม
    je   work
    jmp  qword ptr [r11 + 16]         # ไม่มี: ไปที่ที่เกมจะไปอยู่แล้ว
work:
    push rdi; push rsi; push rdx      # ของเกม ต้องคืนให้ครบ
    mov  rdi, [r11 + 32]; mov rsi, [r11 + 40]; mov rdx, [r11 + 48]
    call qword ptr [r11 + 24]
    movabs r11, {BOX:#x}              # ฟังก์ชันที่เรียกอาจใช้ r11 ไปแล้ว
    mov  [r11 + 56], rax
    mov  qword ptr [r11], 3           # เสร็จแล้ว
    pop  rdx; pop rsi; pop rdi
    jmp  qword ptr [r11 + 16]
"""
u.mem_write(CAVE, asm("\n".join(l.split("#")[0] for l in GATE.splitlines()), CAVE)); put(NEXT, PAD)
frame(); assert get(COUNT) == 0
put(SLOT, CAVE); frame(); frame()
print(f"1. ย้าย pointer 8 ไบต์: เกมผ่านด่านของเรา {get(COUNT)} ครั้ง และยังเห็นปุ่ม {get(BUTTONS) & 0xffffffff:#x} เหมือนเดิม")

def errand(fn, *args):
    """ฝากงาน: เขียนรายละเอียดก่อน เขียน 1 ทีหลังสุด แล้วรอให้เธรดของเกมผ่านมา"""
    put(FN, fn, *args); put(STATE, 1); frame()
    assert get(STATE) == 3; put(STATE, 0); return get(RESULT)
mem = errand(MMAP, 0, 0x1000, 3)
print(f"2. ให้เกมขอหน่วยความจำเอง: ได้ {mem:#x}")

# module ของเรา ประกอบเหมือนอยู่ที่ 0 จึงรันที่ไหนไม่ได้จนกว่าจะ "ย้ายบ้าน"
MODULE = asm("movabs rax, 0x1111111111111111; call rax; movabs r10, 0x2222222222222222; mov ecx, [rsi]; mov [r10], rcx; inc qword ptr [r10 + 8]; ret")
SEEN = mem + 0x800
ready = MODULE.replace(b"\x11" * 8, struct.pack("<Q", PAD)).replace(b"\x22" * 8, struct.pack("<Q", SEEN))
u.mem_write(mem, ready)
print(f"3. ตัวโหลดเติมที่อยู่ 2 จุดใน module: ฟังก์ชันจอยของระบบ {PAD:#x} และตัวแปรของเรา {SEEN:#x}")
put(NEXT, mem)
try: frame(); raise SystemExit("ไม่ควรรันได้")
except UcError as e: print(f"4. ลองรันทันที: เกมเด้ง ({e}) เพราะหน่วยความจำนี้อ่านกับเขียนได้เท่านั้น")
u.mem_protect(mem, 0x1000, UC_PROT_ALL); frame(); frame()   # บนเครื่องจริง memps แก้บันทึกของ kernel ตรงนี้
print(f"5. ให้รันได้แล้ว: module เห็นปุ่ม {get(SEEN):#x} มาแล้ว {get(SEEN + 8)} เฟรม และเกมได้ {get(BUTTONS) & 0xffffffff:#x}")
assert get(SEEN) == 0x4000 and get(SEEN + 8) == 2
put(NEXT, PAD); put(SLOT, PAD); n = get(SEEN + 8); frame(); assert get(SEEN + 8) == n
print("6. ถอนออก: ชี้กลับที่เดิม เกมเดินต่อโดยไม่ผ่านโค้ดของเรา")
