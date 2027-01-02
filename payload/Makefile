# make            the payload, memps.elf (needs PS5_PAYLOAD_SDK)
# make host       a Linux build that stands in for the console, for tests
# make send PS5_HOST=192.168.1.50
PS5_HOST ?= ps5
PS5_PORT ?= 9021
VER := $(shell cat ../VERSION)
SRCS := main.c code.c find.c patch.c asm.c hook.c mcp.c watch.c record.c calls.c buddy.c buddy_game.c cheats.c refs.c sig.c scan.c ptr.c mod.c mem.c table.c value.c log.c settings.c trainer.c places.c overlay.c
HDRS := app.h buddy.h code.h trace.h asm.h hook.h mcp.h refs.h sig.h trainer.h page.S gate.S inside/inside.so inside/inside.h menu.h font/menu.ttf build-page/page.html trainer.html ../VERSION Makefile
PS5 := sys_ps5.c write_dmap.c write_ptrace.c trace_ps5.c pages.c
CFLAGS := -DAPP_VERSION='"$(VER)"' -std=gnu11 -O3 -g -Wall -Wextra -Werror -I.
# Zydis turns code into instructions: git submodule update --init --recursive
Z := $(addprefix zydis/src/,Decoder.c DecoderData.c Encoder.c EncoderData.c Formatter.c FormatterATT.c FormatterBase.c FormatterBuffer.c FormatterIntel.c MetaInfo.c Mnemonic.c Register.c Segment.c SharedData.c String.c Utils.c Zydis.c)
ZFLAGS := -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD -DZYAN_NO_LIBC -isystem zydis/include -isystem zydis/dependencies/zycore/include
CFLAGS += $(ZFLAGS)
SDK_CC := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
# Dear ImGui draws the menu over the game: git submodule, too. No C++ library is needed for it.
IFLAGS := -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -Iimgui -I. -DIMGUI_DISABLE_DEMO_WINDOWS -DIMGUI_DISABLE_DEBUG_TOOLS -DIMGUI_DISABLE_FILE_FUNCTIONS -DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS
M := menu imgui/imgui imgui/imgui_draw imgui/imgui_tables imgui/imgui_widgets

all: memps.elf
ifeq ($(wildcard zydis/dependencies/zycore/include),)
$(error Zydis is missing: git submodule update --init --recursive)
endif
ifeq ($(wildcard imgui/imgui.cpp),)
$(error Dear ImGui is missing: git submodule update --init --recursive)
endif
build-ps5/%.o: zydis/src/%.c
	@mkdir -p $(@D)
	$(SDK_CC) -march=znver2 -Os -w $(ZFLAGS) -Izydis/src -c -o $@ $<
build-host/%.o: zydis/src/%.c
	@mkdir -p $(@D)
	$(CC) -Os -w $(ZFLAGS) -Izydis/src -c -o $@ $<
build-ps5/%.o: %.cpp menu.h
	@mkdir -p $(@D)
	$(SDK_CC)++ -march=znver2 -O2 -Wall -Wextra $(IFLAGS) -c -o $@ $<
build-host/%.o: %.cpp menu.h
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -O2 -Wall -Wextra $(IFLAGS) -c -o $@ $<
# The page, with what it shares with the app for Windows.
build-page/page.html: page.html cheats.js
	@mkdir -p $(@D)
	sed -e '/@cheats.js@/{r cheats.js' -e 'd;}' page.html > $@
# Runs in the game, see overlay.c; the same file for the console and for the tests.
inside/inside.so: inside/inside.c inside/inside.h inside/Makefile
	$(MAKE) -s -C inside CC="$(CC)"
# A trainer is memps once more with another page and a place for its contents. memps carries it, packed.
trainer.elf: $(Z:zydis/src/%.c=build-ps5/%.o) $(M:%=build-ps5/%.o) $(SRCS) $(PS5) ps5.h pages.h blob.S $(HDRS)
	@test -n "$(PS5_PAYLOAD_SDK)" || { echo "set PS5_PAYLOAD_SDK"; exit 1; }
	$(SDK_CC) $(CFLAGS) -DTRAINER=1 -march=znver2 -s -o $@ $(SRCS) $(PS5) page.S gate.S blob.S $(Z:zydis/src/%.c=build-ps5/%.o) $(M:%=build-ps5/%.o) -lSceNetCtl -lkernel_sys -lpthread
memps.elf: trainer.elf
	gzip -9nc trainer.elf > build-ps5/trainer.gz
	$(SDK_CC) $(CFLAGS) -DTRAINER_FILE='"build-ps5/trainer.gz"' -march=znver2 -o $@ $(SRCS) $(PS5) page.S gate.S $(Z:zydis/src/%.c=build-ps5/%.o) $(M:%=build-ps5/%.o) -lSceNetCtl -lkernel_sys -lpthread
host: memps-host
trainer-host: $(Z:zydis/src/%.c=build-host/%.o) $(M:%=build-host/%.o) $(SRCS) sys_host.c trace_host.c blob.S $(HDRS)
	$(CC) $(CFLAGS) $(HOST_FLAGS) -DTRAINER=1 -o $@ $(SRCS) sys_host.c trace_host.c page.S gate.S blob.S $(Z:zydis/src/%.c=build-host/%.o) $(M:%=build-host/%.o) -lpthread -lm
memps-host: trainer-host
	gzip -1nc trainer-host > build-host/trainer.gz
	$(CC) $(CFLAGS) $(HOST_FLAGS) -DTRAINER_FILE='"build-host/trainer.gz"' -o $@ $(SRCS) sys_host.c trace_host.c page.S gate.S $(Z:zydis/src/%.c=build-host/%.o) $(M:%=build-host/%.o) -lpthread -lm
send: memps.elf
	nc -w 5 $(PS5_HOST) $(PS5_PORT) < memps.elf
clean:
	rm -rf inside/inside.so memps.elf trainer.elf memps-host trainer-host build-ps5 build-host build-page
.PHONY: all host send clean
