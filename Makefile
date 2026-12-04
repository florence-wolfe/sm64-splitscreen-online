# Runs inside the libdragon-sdk Docker image; see README.md. Only the toolchain is used, not libdragon:
# the hook runs inside a libultra game.

# Memory layout, shared by the loader, the linker scripts and the patcher (see docs/hack-notes.md).
# The blob ends where the Ares link's mailbox starts (src/link_ares.c); ROM from 0x7C8000 is free.
BLOB_RAM   := 0x80258000
BLOB_ROM   := 0x7C8000
BLOB_SIZE  := 0x18000
LOADER_RAM := 0x80153C98
LOADER_MAX := 0x48

# AUTOPLAY=1 adds scripted player 1 input (src/autoplay.c) for unattended test runs. It builds into
# its own directory because make doesn't track flags.
AUTOPLAY ?= 0
# FIXED_TICKS=0 keeps Kaze's real-time logic scheduling (src/tick.c) for comparison.
FIXED_TICKS ?= 1
# VIEW=1 or VIEW=2 draws only that player's view, full screen (src/view.c); unset keeps Kaze's split
# screen.
VIEW ?=
# RECORD=1 logs player 1's input over IS-Viewer; REPLAY=<log> plays such a log back (src/replay.c).
RECORD ?= 0
REPLAY ?=
# ROOM_FIX=0 keeps Kaze's room callback (src/room.c), to show the room test catches its divergence.
ROOM_FIX ?= 1
# NET=1 plays a lockstep game with another console over the link (src/net.c) instead of the player 2
# mirror, either player's side, as the computer says when the consoles connect. LINK=ares
# (src/link_ares.c) or LINK=sc64 (src/link_sc64.c, USB on a SummerCart64).
NET ?= 0
LINK ?= ares
# LOCAL=1 (not with NET=1) leaves out the player 2 mirror: player 2 plays from controller 2, as in
# Kaze's hack, for trying things on one console or in one Ares.
LOCAL ?= 0
# Quick display shows each pass's frame at the end of that pass instead of the next, when the RDP
# finishes it in time (src/display.c): a pass (33 ms) less between the controller and the screen. It's
# for single-view builds (NET=1, or LOCAL=1 with VIEW), and on in them; QUICK_DISPLAY=0 builds (in
# .../no-quick-display/) show each frame a pass later, as Kaze's game does.
QUICK_DISPLAY_BUILD := $(if $(or $(filter 1,$(NET)),$(and $(filter 1,$(LOCAL)),$(VIEW))),1)
QUICK_DISPLAY ?= $(if $(QUICK_DISPLAY_BUILD),1,0)
# Net and local builds take vanilla's HUD font (its D) from Super Mario 64 (USA) (tools/patch_rom.py).
VANILLA ?= vanilla.z64
VANILLA_FONT_ROM := 0x7E0000
BUILD_DIR := build$(if $(filter 1,$(AUTOPLAY)),/autoplay)$(if $(filter 1,$(RECORD)),/record)$(if $(REPLAY),/replay-$(basename $(notdir $(REPLAY))))$(if $(filter 0,$(FIXED_TICKS)),/realtime)$(if $(filter 0,$(ROOM_FIX)),/no-room-fix)$(if $(filter 1,$(NET)),/net$(if $(filter sc64,$(LINK)),-sc64))$(if $(filter 1,$(LOCAL)),/local)$(if $(VIEW),/view$(VIEW))$(if $(and $(QUICK_DISPLAY_BUILD),$(filter 0,$(QUICK_DISPLAY))),/no-quick-display)
OUT := $(BUILD_DIR)/sm64-splitscreen-online.z64

CC      := mips64-elf-gcc
LD      := mips64-elf-ld
OBJCOPY := mips64-elf-objcopy
NM      := mips64-elf-nm

# o32 matches the game's calling convention. -G0 keeps globals out of a gp-relative area the game
# doesn't set up for us.
ARCH_FLAGS := -mabi=32 -march=vr4300 -mtune=vr4300 -mfix4300 -G0 -mno-abicalls -fno-pic
# EXTRA_CFLAGS is for one-off diagnostic defines such as -DPERF_DETAIL_FROM=... (rebuild from clean).
CFLAGS  := $(ARCH_FLAGS) -std=gnu11 -O2 -ffreestanding -fno-builtin -Wall -Wextra -Werror $(EXTRA_CFLAGS)
ASFLAGS := $(ARCH_FLAGS) -Wa,--fatal-warnings \
	-DBLOB_RAM=$(BLOB_RAM) -DBLOB_ROM=$(BLOB_ROM) -DBLOB_SIZE=$(BLOB_SIZE)
LDFLAGS := -L src --no-warn-rwx-segments

all: $(OUT)
.PHONY: all clean patch

# The release patch (NET=1): from Super Mario 64 (USA) to this build, Kaze's hack included. Not named
# like the ROM: emulators such as Ares apply a .bps named like the ROM to it when loading it.
patch: $(BUILD_DIR)/sm64-online.bps
$(BUILD_DIR)/sm64-online.bps: $(OUT) $(VANILLA) tools/bps.py
	python3 tools/bps.py create $(VANILLA) $(OUT) $@

ifeq ($(FIXED_TICKS),0)
CFLAGS += -DREALTIME_TICKS
PATCH_FLAGS += --realtime-ticks
endif

ifeq ($(ROOM_FIX),0)
PATCH_FLAGS += --no-room-fix
endif

# NET=1 and LOCAL=1 builds have NPC dialogs and signs (src/vanilla.c, and src/signs.c for the signs Kaze
# left out of the levels), with the vanilla NPC code they need (vanilla/transplant.bin, made by
# tools/kaze_audit/transplant.py); VANILLA_DIALOGS=0 keeps Kaze's.
VANILLA_DIALOGS ?= 1
VANILLA_TRANSPLANT_RAM := 0x80271000
VANILLA_TRANSPLANT_ROM := 0x7F0000
VANILLA_TRANSPLANT_SIZE := 0x10000
ifneq ($(filter 1,$(NET) $(LOCAL)),)
ifeq ($(VANILLA_DIALOGS),1)
PATCH_FLAGS += --vanilla-dialogs --transplant vanilla/transplant
CFLAGS += -DVANILLA_TRANSPLANT -DVANILLA_TRANSPLANT_RAM=$(VANILLA_TRANSPLANT_RAM) \
	-DVANILLA_TRANSPLANT_ROM=$(VANILLA_TRANSPLANT_ROM) -DVANILLA_TRANSPLANT_SIZE=$(VANILLA_TRANSPLANT_SIZE)
endif
endif

ifneq ($(VIEW),)
ifeq ($(filter 1 2,$(VIEW)),)
$(error VIEW must be 1 or 2)
endif
CFLAGS += -DLOCAL_PLAYER=$(shell expr $(VIEW) - 1)
PATCH_FLAGS += --single-view
endif

ifeq ($(NET),1)
ifneq ($(VIEW),)
$(error NET=1 builds play either player, so leave VIEW out)
endif
ifeq ($(FIXED_TICKS),0)
$(error NET=1 needs fixed ticks)
endif
CFLAGS += -DNET -DMODES -DVANILLA_FONT_ROM=$(VANILLA_FONT_ROM)
PATCH_FLAGS += --single-view --credit --notices --modes --vanilla-gameplay --vanilla $(VANILLA) --vanilla-font-rom $(VANILLA_FONT_ROM)
VANILLA_INPUTS := $(VANILLA)
ifeq ($(LINK),sc64)
CFLAGS += -DLINK_SC64
else ifneq ($(LINK),ares)
$(error LINK must be ares or sc64)
endif
endif

ifeq ($(LOCAL),1)
ifeq ($(NET),1)
$(error LOCAL=1 is for playing without the network, so leave NET out)
endif
# Game modes (src/modes.c) draw their text with src/notice.c, as net builds do.
CFLAGS += -DLOCAL -DMODES -DVANILLA_FONT_ROM=$(VANILLA_FONT_ROM)
PATCH_FLAGS += --credit --notices --modes --vanilla-gameplay --vanilla $(VANILLA) --vanilla-font-rom $(VANILLA_FONT_ROM)
VANILLA_INPUTS := $(VANILLA)
endif

ifeq ($(QUICK_DISPLAY),1)
ifeq ($(QUICK_DISPLAY_BUILD),)
$(error QUICK_DISPLAY=1 is for single-view builds: NET=1, or LOCAL=1 with VIEW)
endif
CFLAGS += -DQUICK_DISPLAY
endif

ifeq ($(AUTOPLAY),1)
CFLAGS += -DAUTOPLAY
BLOB_SOURCES := $(wildcard src/*.c)
else
BLOB_SOURCES := $(filter-out src/autoplay.c,$(wildcard src/*.c))
endif
BLOB_OBJS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(BLOB_SOURCES))

ifeq ($(RECORD),1)
CFLAGS += -DRECORD
endif

ifneq ($(REPLAY),)
CFLAGS += -DREPLAY
BLOB_OBJS += $(BUILD_DIR)/replay_inputs.o

$(BUILD_DIR)/replay_inputs.c: $(REPLAY) tools/replay_to_c.py
	@mkdir -p $(dir $@)
	python3 tools/replay_to_c.py $(REPLAY) > $@

$(BUILD_DIR)/replay_inputs.o: $(BUILD_DIR)/replay_inputs.c src/replay.h src/hack.h
	$(CC) $(CFLAGS) -Isrc -c $< -o $@
endif

# Net builds: the intro's subtitle as "Online Multiplayer" (src/title.c), made from the base ROM's.
ifeq ($(NET),1)
BLOB_OBJS += $(BUILD_DIR)/subtitle.o

$(BUILD_DIR)/subtitle.c: baserom.z64 tools/subtitle.py
	@mkdir -p $(dir $@)
	python3 tools/subtitle.py baserom.z64 > $@

$(BUILD_DIR)/subtitle.o: $(BUILD_DIR)/subtitle.c src/title.h src/hack.h
	$(CC) $(CFLAGS) -Isrc -c $< -o $@
endif

$(BUILD_DIR)/%.o: src/%.c $(wildcard src/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/loader.o: src/loader.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/blob.elf: $(BLOB_OBJS) src/blob.ld src/hack.ld
	$(LD) $(LDFLAGS) -T src/blob.ld --defsym=BLOB_RAM=$(BLOB_RAM) --defsym=BLOB_SIZE=$(BLOB_SIZE) \
		-o $@ $(BLOB_OBJS)

# The patcher points the game's calls at blob functions by name.
$(BUILD_DIR)/blob.syms: $(BUILD_DIR)/blob.elf
	$(NM) $< > $@

$(BUILD_DIR)/loader.elf: $(BUILD_DIR)/loader.o src/loader.ld src/hack.ld
	$(LD) $(LDFLAGS) -T src/loader.ld --defsym=LOADER_RAM=$(LOADER_RAM) \
		--defsym=LOADER_MAX=$(LOADER_MAX) -o $@ $<

$(BUILD_DIR)/%.bin: $(BUILD_DIR)/%.elf
	$(OBJCOPY) -O binary $< $@

$(OUT): baserom.z64 $(VANILLA_INPUTS) $(BUILD_DIR)/loader.bin $(BUILD_DIR)/blob.bin $(BUILD_DIR)/blob.syms tools/patch_rom.py
	python3 tools/patch_rom.py baserom.z64 $(BUILD_DIR)/loader.bin $(BUILD_DIR)/blob.bin \
		$(BUILD_DIR)/blob.syms $@ \
		--blob-ram $(BLOB_RAM) --blob-rom $(BLOB_ROM) --blob-size $(BLOB_SIZE) --loader-ram $(LOADER_RAM) \
		$(PATCH_FLAGS)

clean:
	rm -rf $(BUILD_DIR)
