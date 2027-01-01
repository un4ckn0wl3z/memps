CFLAGS := -std=gnu11 -O1 -Wall -Wextra -Werror
all: memps-target.elf
memps-target.elf: target.c
	$(PS5_PAYLOAD_SDK)/bin/prospero-clang -DPS5 $(CFLAGS) -o $@ $< -lScePad -lkernel_sys -lpthread
host: target-host
target-host: target.c
	$(CC) $(CFLAGS) -rdynamic -o $@ $< -lpthread
clean:
	rm -f memps-target.elf target-host
.PHONY: all host clean
