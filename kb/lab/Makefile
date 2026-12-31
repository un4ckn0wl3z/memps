# minigame.elf มากับ repo แล้ว ไม่ต้อง build เองก็ทำบทเรียนได้
# ช่องว่างระหว่างฟังก์ชันเป็น int3 (CC) เหมือนใน eboot ของ PS5 เพราะใช้ -ffunction-sections กับ lld เหมือนกัน
CLANG ?= clang
# names.txt คือชื่อฟังก์ชันจริง ใช้ตรวจคำตอบ
minigame.elf: game.c Makefile
	$(CLANG) --target=x86_64-linux-gnu -march=x86-64-v2 -std=gnu11 -O2 -Wall -Wextra -ffreestanding -fno-stack-protector -fno-omit-frame-pointer -fno-vectorize -fno-slp-vectorize -fno-unroll-loops -ffp-contract=off -ffunction-sections -fno-asynchronous-unwind-tables -nostdlib -static -fuse-ld=lld -Wl,--build-id=none -Wl,-z,separate-loadable-segments -o $@ game.c
	llvm-nm -n $@ | awk '{print $$1, $$3}' > names.txt
	llvm-strip $@
