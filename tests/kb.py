"""Do the lessons in kb/ still say what they promise?   pip install -r kb/requirements.txt; python3 tests/kb.py"""
import os, subprocess, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); S = ROOT + "/kb/scripts"; fails = 0
def run(want, *a, never=()):
    global fails
    r = subprocess.run([sys.executable, *a], cwd=S, capture_output=True, text=True, timeout=180); t = r.stdout + r.stderr; ok = r.returncode == 0 and all(w in t for w in want) and not any(n in t for n in never); fails += not ok
    print("ok  " if ok else "FAIL", *a, "" if ok else t[-1500:])
run(["<- โค้ด", "ไม่มีในไฟล์"], "01_elf.py", "+4DE8", "+13E0"); run(["109 ฟังก์ชัน"], "02_functions.py"); run(["sub       rcx, rsi"], "02_functions.py", "+15B0")
run(["+15B0: 1 ที่", "+4DE8: 10 ที่", "mov qword ptr [rip"], "03_who.py", "+15B0", "+4DE8"); run(['"stamina":47.3', '"clip":29'], "04_play.py", "rs"); run(["stamina = 50.0 จาก 50.0", "stamina = 44.5   focus = 12.5"], "05_part.py")
run(["คืนค่า 0, เหลือ 180", "sub       rcx, rsi"], "06_call.py"); run(["รวม 102   สำเนาที่ +50 = 102", '"health":999.0', "ขีด: 120.0", "111.0 (120 - 9)"], "07_decode.py"); run(["you 50.0 -> 50.0", "enemy 50.0 -> 41.8", "ผ่านทุกข้อ"], "08_hook.py")
for way, first in (("+4DE0,90,3C8", "stamina_change"), ("+4DE0,C0,2F0,58", "ability_"), ("+4DE8,2A0,328,14", "weapon_use"), ("+4DE8,2A8", "pay"), ("+4DE0,50,110,50", "box_change")): run([first, "เขียนค่านี้"], "09_follow.py", way, "--names", never=("_step", "_fill"))
run(["vaddss"], "10_avx.py"); run(["UC_ERR_FETCH_PROT", "0x4000 มาแล้ว 2 เฟรม", "6. ถอนออก"], "11_inside.py")
run(["วาดซ้ำ 40 จุด, มีกฎ วาดซ้ำ 0 จุด", "ไบต์ 0, 4, 8, 16", "ต้องเก็บจริง 239 ชิ้น = 60 KB, 560 งาน", "ตรงกับภาพทุกจุด", "กดลง: ส่งใหม่ 33 ชิ้น", "GOD MODE = True"], "12_imgui.py")
if os.uname().sysname == "Linux":
    ok = subprocess.run(["gcc", "-O1", "-Wall", "-Wextra", "-Werror", "-o", "/tmp/kb-native", S + "/native.c"]).returncode == 0 and "เหลือ 41.75 จาก 50" in subprocess.run(["/tmp/kb-native", ROOT + "/kb/lab/minigame.elf"], capture_output=True, text=True).stdout; fails += not ok; print("ok  " if ok else "FAIL", "native.c")
print(f"\n{fails} failed"); sys.exit(bool(fails))
