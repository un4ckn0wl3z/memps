"""บทที่ 6: เรียกฟังก์ชันเดียวกับผู้เล่นที่เราปั้นขึ้นเอง

เกมไม่ได้รันเลย: เราสร้างหน่วยความจำเท่าที่ฟังก์ชันแตะ แล้วดูว่ามันทำอะไร"""
from lab import *
g = Game()                                   # ไม่ boot: ยังไม่มีผู้เล่นคนไหน
PAY = number("+15B0")
# จากโค้ด: อ่านและเขียน 8 ไบต์ที่ rdi+2A8, rsi คือราคา
person = g.new(0x400)
g.put(person + 0x2A8, "Q", 500)
for price in (120, 200, 300):
    r = g.call(PAY, person, price)
    print(f"จ่าย {price}: คืนค่า {r}, เหลือ {g.u64(person + 0x2A8)}")
print("\nดูทีละคำสั่ง ตอนเงินไม่พอ:")
g.call(PAY, person, 9999, trace=True)
