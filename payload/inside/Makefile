# The part that lives in the game: one file without a system, the same for the console and for the tests.
inside.so: inside.c inside.h Makefile
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Werror -shared -fPIC -ffreestanding -fno-stack-protector -fcf-protection=none -fvisibility=hidden -fno-asynchronous-unwind-tables -nostdlib -nostartfiles \
	 -Wl,-e,inside_start -Wl,-z,norelro -Wl,-z,now -Wl,-z,max-page-size=4096 -Wl,--build-id=none -s -o $@ inside.c
