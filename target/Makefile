CFLAGS := -std=gnu11 -O1 -Wall -Wextra -Werror
all: memps-target.elf
memps-target.elf: target.c
	$(PS5_PAYLOAD_SDK)/bin/prospero-clang -DPS5 $(CFLAGS) -o $@ $< -lScePad -lkernel_sys -lpthread
host: target-host target-host-ps4
target-host: target.c
	$(CC) $(CFLAGS) -rdynamic -o $@ $< -lpthread
# As a PS4 game is laid out: constants behind the code in the same area, and then whole pages of nothing.
part = $(shell $(CC) -print-file-name=$(1))
target-host-ps4: target.c tail.S
	$(CC) $(CFLAGS) -rdynamic -nostartfiles -o $@ $(call part,Scrt1.o) $(call part,crti.o) $(call part,crtbeginS.o) target.c -lpthread $(call part,crtendS.o) $(call part,crtn.o) tail.S
clean:
	rm -f memps-target.elf target-host target-host-ps4
.PHONY: all host clean
