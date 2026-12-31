"""บทที่ 4: เล่นเกมใน Unicorn   python 04_play.py [คำสั่ง]   ไม่ใส่คำสั่ง = เล่นเอง"""
import sys
from lab import *
KEYS = "r วิ่ง · z พัก · f focus · s ยิง · h โดนยิง · l บรรจุกระสุน · m กินยา · b ซื้อของ · q ออก"
g = Game(); print(g.boot())
if len(sys.argv) > 1:
    for k in sys.argv[1]: print(f"[{k}]\n{g.send(k)}")
else:
    print(KEYS)
    while (k := input("> ").strip()[:1]) != "q": print(g.send(k) if k else KEYS)
