"""เครื่องมือกลางของทุกบทเรียน: อ่านไฟล์ ELF, แปลงที่อยู่, หาฟังก์ชัน และรันเกมใน Unicorn

ใช้กับไฟล์อื่นได้ด้วย: ตั้ง LAB_FILE=ชื่อไฟล์ (ELF x86-64 ที่ไม่ได้เข้ารหัส)"""
import os, struct, sys
import capstone
if hasattr(sys.stdout, "reconfigure"): sys.stdout.reconfigure(encoding="utf-8")  # ให้หน้าจอ Windows แสดงภาษาไทยได้

HERE = os.path.dirname(os.path.abspath(__file__))
FILE = os.environ.get("LAB_FILE") or os.path.join(HERE, "..", "lab", "minigame.elf")
DATA = open(FILE, "rb").read()

# ---------- ไฟล์ ----------
# program header บอกว่าส่วนไหนของไฟล์ (offset) ไปอยู่ที่ไหนในหน่วยความจำ (va)
_phoff, = struct.unpack_from("<Q", DATA, 0x20)
_phsize, _phnum = struct.unpack_from("<HH", DATA, 0x36)
ENTRY, = struct.unpack_from("<Q", DATA, 0x18)
SEGMENTS = []  # (va, offset, ขนาดในไฟล์, ขนาดในหน่วยความจำ, สิทธิ์)
for i in range(_phnum):
    kind, flags, off, va, _, size, memory, _ = struct.unpack_from("<IIQQQQQQ", DATA, _phoff + i * _phsize)
    if kind == 1: SEGMENTS.append((va, off, size, memory, "".join(c for c, bit in (("r", 4), ("w", 2), ("x", 1)) if flags & bit)))
BASE = min(s[0] for s in SEGMENTS)
CODE = next(s for s in SEGMENTS if "x" in s[4])

def offset(va):
    """va -> ตำแหน่งในไฟล์ (None: ไม่มีในไฟล์ เช่นตัวแปรที่เริ่มเป็น 0)"""
    for a, off, size, _, _ in SEGMENTS:
        if a <= va < a + size: return off + va - a
def read(va, n):
    o = offset(va)
    return DATA[o:o + n] if o is not None else b""

# ---------- โค้ด ----------
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
md.detail = True

def functions():
    """ที่อยู่เริ่มของทุกฟังก์ชัน ใช้กติกาเดียวกับ memps:
    ฟังก์ชันจบหลัง ret หรือ jmp เมื่อไม่มี jump ก่อนหน้านั้นที่กระโดดไปไกลกว่า"""
    va, off, size, _, _ = CODE
    code, at, inside, far, out = DATA[off:off + size], 0, False, 0, []
    while at < size:
        if code[at] == 0xCC: inside = False; at += 1; continue              # int3: ช่องว่างระหว่างฟังก์ชัน
        i = next(md.disasm(code[at:at + 15], va + at, 1), None)
        if not i: inside = False; at += 1; continue
        if not inside and not i.mnemonic.startswith("nop"): inside = True; far = i.address; out.append(i.address)
        jump = i.mnemonic.startswith("j") and i.operands[0].type == capstone.x86.X86_OP_IMM
        if jump and far < i.operands[0].imm < i.address + 0x400: far = i.operands[0].imm
        if (i.mnemonic in ("ret", "jmp", "ud2")) and i.address + i.size > far: inside = False
        at += i.size
    return out
_starts = None
def starts():
    global _starts
    if _starts is None: _starts = functions()
    return _starts
def function_of(va):
    import bisect
    k = bisect.bisect_right(starts(), va) - 1
    return starts()[k] if k >= 0 else None
def body(f):
    """คำสั่งทั้งหมดของฟังก์ชันที่เริ่มที่ f"""
    s = starts(); k = s.index(f); end = s[k + 1] if k + 1 < len(s) else CODE[0] + CODE[2]
    out = list(md.disasm(read(f, end - f).rstrip(b"\xcc"), f))
    while out and out[-1].mnemonic.startswith("nop"): out.pop()
    return out
def show(i): return f"{i.address:x}  {i.mnemonic:9} {i.op_str}"

# ---------- รันใน Unicorn ----------
class Game:
    """CPU จำลองที่มีเกมอยู่ข้างใน ไม่ต้องมี Linux และแตะอะไรนอกโปรแกรมนี้ไม่ได้

    g = Game()        ยังไม่รันอะไร มีแค่โค้ดกับตัวแปรจากไฟล์
    g.boot()          รันเกมตั้งแต่ต้นจนถึงตอนที่มันรอคำสั่ง
    g.send("r")       กดคำสั่งในเกม
    g.call(f, rdi=…)  เรียกฟังก์ชันเดียวตรงๆ"""
    STACK, STOP, HEAP = 0x7F0000000000, 0x7E0000000000, 0x10000000
    ARGS = ("rdi", "rsi", "rdx", "rcx", "r8", "r9")
    def __init__(self):
        import unicorn, unicorn.x86_const as x
        self.x, self.unicorn = x, unicorn
        self.uc = uc = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_64)
        for va, off, size, memory, _ in SEGMENTS:
            lo, hi = va & ~0xFFF, (va + memory + 0xFFF) & ~0xFFF
            uc.mem_map(lo, hi - lo)
            uc.mem_write(va, DATA[off:off + size])
        uc.mem_map(self.STACK - 0x100000, 0x200000)
        uc.mem_map(self.STOP, 0x1000)                      # ฟังก์ชันที่เราเรียกจะ ret มาที่นี่ แล้วเราหยุด
        uc.mem_map(self.HEAP, 0x100000)
        self.free, self.screen, self.keys, self.waiting = self.HEAP, [], [], None
        uc.hook_add(unicorn.UC_HOOK_INSN, self._syscall, None, 1, 0, x.UC_X86_INS_SYSCALL)
    def reg(self, name, value=None):
        r = getattr(self.x, "UC_X86_REG_" + name.upper())
        if value is None: return self.uc.reg_read(r)
        self.uc.reg_write(r, value)
    # หน่วยความจำ
    def read(self, a, n): return bytes(self.uc.mem_read(a, n))
    def write(self, a, b): self.uc.mem_write(a, bytes(b))
    def _get(self, a, f): return struct.unpack("<" + f, self.read(a, struct.calcsize(f)))[0]
    def u16(self, a): return self._get(a, "H")
    def u32(self, a): return self._get(a, "I")
    def u64(self, a): return self._get(a, "Q")
    def f32(self, a): return self._get(a, "f")
    def put(self, a, f, *v): self.write(a, struct.pack("<" + f, *v))
    def new(self, size):
        """ขอที่ว่างไว้สร้าง object ปลอม"""
        a = self.free; self.free += (size + 31) & ~15; return a
    # "ระบบปฏิบัติการ" ของเกม: เกมนี้ใช้แค่สี่อย่าง
    def _syscall(self, uc, _):
        n = self.reg("rax")
        if n == 9: self.reg("rax", self.new(self.reg("rsi")))                                       # mmap
        elif n == 1: self.screen += self.read(self.reg("rsi"), self.reg("rdx")).decode().splitlines(); self.reg("rax", self.reg("rdx"))  # write
        elif n == 0:                                                                               # read: รอคนกดปุ่ม
            if self.keys: self.uc.mem_write(self.reg("rsi"), self.keys.pop(0).encode()); self.reg("rax", 1)
            else: self.waiting = self.reg("rip"); uc.emu_stop()
        else: self.waiting = None; uc.emu_stop()                                                   # exit
    def _run(self, a): self.uc.emu_start(a, self.STOP, count=50_000_000)
    def boot(self):
        self.reg("rsp", self.STACK)
        self._run(ENTRY)
        return self.last()
    def send(self, keys):
        """กดปุ่มแล้วรันต่อจนเกมรออีกครั้ง"""
        assert self.waiting, "ต้อง boot() ก่อน"
        self.keys += list(keys)
        self.reg("rax", 0)
        self._run(self._resume())
        return self.last()
    def _resume(self):  # ทำคำสั่ง syscall ที่ค้างไว้อีกครั้ง
        a = self.waiting
        return a if self.read(a, 2) == b"\x0f\x05" else a - 2
    def last(self): return "\n".join(self.screen[-2:])
    def call(self, f, *args, xmm0=None, trace=False, **regs):
        """เรียกฟังก์ชันที่ f: อาร์กิวเมนต์ตามลำดับ rdi, rsi, rdx, … ส่วนเลขทศนิยมตัวแรกใส่ใน xmm0
        คืนค่า rax และดูเลขทศนิยมที่คืนมาได้ที่ g.float()"""
        keep = {r: self.reg(r) for r in ("rsp", "rbp", "rbx", "r12", "r13", "r14", "r15", *self.ARGS)}
        sp = self.STACK - 0x80000 - 8
        self.put(sp, "Q", self.STOP)                                                               # ที่อยู่ที่จะ ret กลับ
        self.reg("rsp", sp)
        for name, v in {**dict(zip(self.ARGS, args)), **regs}.items(): self.reg(name, v & (1 << 64) - 1)
        if xmm0 is not None: self.reg("xmm0", struct.unpack("<I", struct.pack("<f", xmm0))[0])
        if trace: self.uc.ctl_flush_tb()                                                           # ลืมโค้ดที่แปลไว้แล้ว ไม่งั้น hook ใหม่จะไม่เห็นมัน
        hook = self.uc.hook_add(self.unicorn.UC_HOOK_CODE, lambda uc, a, n, _: print("   ", show(next(md.disasm(self.read(a, n), a))))) if trace else None
        try: self._run(f)
        finally:
            if hook: self.uc.hook_del(hook)
            rax = self.reg("rax")
            for r, v in keep.items(): self.reg(r, v)
        return rax
    def float(self): return struct.unpack("<f", struct.pack("<I", self.reg("xmm0") & 0xFFFFFFFF))[0]

def number(s):
    """'1320', '201320' หรือ 'eboot.bin+1320' -> va"""
    v = int(s.split("+")[-1], 16)
    return v + BASE if v < BASE else v
def place(va): return f"+{va - BASE:X}"
