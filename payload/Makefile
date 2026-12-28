# make            the payload, memps.elf (needs PS5_PAYLOAD_SDK)
# make host       a Linux build that stands in for the console, for tests
# make send PS5_HOST=192.168.1.50
PS5_HOST ?= ps5
PS5_PORT ?= 9021
VER := $(shell cat ../VERSION)
SRCS := main.c code.c find.c patch.c asm.c hook.c mcp.c watch.c refs.c sig.c scan.c ptr.c mod.c mem.c table.c value.c log.c settings.c
PS5 := sys_ps5.c write_dmap.c write_ptrace.c trace_ps5.c pages.c
CFLAGS := -DAPP_VERSION='"$(VER)"' -std=gnu11 -O3 -g -Wall -Wextra -Werror -I. -DPAGE_FILE='"page.html"'
# Zydis turns code into instructions: git submodule update --init --recursive
Z := $(addprefix zydis/src/,Decoder.c DecoderData.c Encoder.c EncoderData.c Formatter.c FormatterATT.c FormatterBase.c FormatterBuffer.c FormatterIntel.c MetaInfo.c Mnemonic.c Register.c Segment.c SharedData.c String.c Utils.c Zydis.c)
ZFLAGS := -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD -DZYAN_NO_LIBC -isystem zydis/include -isystem zydis/dependencies/zycore/include
CFLAGS += $(ZFLAGS)
SDK_CC := $(PS5_PAYLOAD_SDK)/bin/prospero-clang

all: memps.elf
ifeq ($(wildcard zydis/dependencies/zycore/include),)
$(error Zydis is missing: git submodule update --init --recursive)
endif
build-ps5/%.o: zydis/src/%.c
	@mkdir -p $(@D)
	$(SDK_CC) -march=znver2 -Os -w $(ZFLAGS) -Izydis/src -c -o $@ $<
build-host/%.o: zydis/src/%.c
	@mkdir -p $(@D)
	$(CC) -Os -w $(ZFLAGS) -Izydis/src -c -o $@ $<
memps.elf: $(Z:zydis/src/%.c=build-ps5/%.o) $(SRCS) $(PS5) ps5.h pages.h page.S page.html app.h code.h trace.h asm.h hook.h mcp.h refs.h sig.h ../VERSION Makefile
	@test -n "$(PS5_PAYLOAD_SDK)" || { echo "set PS5_PAYLOAD_SDK"; exit 1; }
	$(SDK_CC) $(CFLAGS) -march=znver2 -o $@ $(SRCS) $(PS5) page.S $(Z:zydis/src/%.c=build-ps5/%.o) -lSceNetCtl -lkernel_sys -lpthread
host: memps-host
memps-host: $(Z:zydis/src/%.c=build-host/%.o) $(SRCS) sys_host.c trace_host.c page.S page.html app.h code.h trace.h asm.h hook.h mcp.h refs.h sig.h ../VERSION Makefile
	$(CC) $(CFLAGS) $(HOST_FLAGS) -o $@ $(SRCS) sys_host.c trace_host.c page.S $(Z:zydis/src/%.c=build-host/%.o) -lpthread -lm
send: memps.elf
	nc -w 5 $(PS5_HOST) $(PS5_PORT) < memps.elf
clean:
	rm -rf memps.elf memps-host build-ps5 build-host
.PHONY: all host send clean
