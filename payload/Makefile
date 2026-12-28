# make            the payload, memps.elf (needs PS5_PAYLOAD_SDK)
# make host       a Linux build that stands in for the console, for tests
# make send PS5_HOST=192.168.1.50
PS5_HOST ?= ps5
PS5_PORT ?= 9021
VER := $(shell cat ../VERSION)
SRCS := main.c scan.c ptr.c mod.c mem.c table.c value.c log.c settings.c
PS5 := sys_ps5.c write_dmap.c write_ptrace.c pages.c
CFLAGS := -DAPP_VERSION='"$(VER)"' -std=gnu11 -O3 -g -Wall -Wextra -Werror -I. -DPAGE_FILE='"page.html"'
SDK_CC := $(PS5_PAYLOAD_SDK)/bin/prospero-clang

all: memps.elf
memps.elf: $(SRCS) $(PS5) ps5.h pages.h page.S page.html app.h ../VERSION Makefile
	@test -n "$(PS5_PAYLOAD_SDK)" || { echo "set PS5_PAYLOAD_SDK"; exit 1; }
	$(SDK_CC) $(CFLAGS) -march=znver2 -o $@ $(SRCS) $(PS5) page.S -lSceNetCtl -lkernel_sys -lpthread
host: memps-host
memps-host: $(SRCS) sys_host.c page.S page.html app.h ../VERSION Makefile
	$(CC) $(CFLAGS) $(HOST_FLAGS) -o $@ $(SRCS) sys_host.c page.S -lpthread -lm
send: memps.elf
	nc -w 5 $(PS5_HOST) $(PS5_PORT) < memps.elf
clean:
	rm -f memps.elf memps-host
.PHONY: all host send clean
