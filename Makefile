# Wii build of SegaSonic The Hedgehog: cheviman/segasonic-port v1.5.0 with patches/segasonic-port-1.5.0-bigendian.patch applied (setup.sh gets both ready).
# Run:  sh setup.sh  once, then  make  [SP=/path/to/a/patched/segasonic-port]
# needs devkitPPC (DEVKITPPC, DEVKITPRO); the output is build/boot.dol
ifeq ($(strip $(DEVKITPPC)),)
$(error DEVKITPPC is not set)
endif
SP      ?= $(abspath third_party/segasonic-port)
WIIDIR  := $(abspath src)
OUT     := $(abspath build)
CXX     := $(DEVKITPPC)/bin/powerpc-eabi-g++
CC      := $(DEVKITPPC)/bin/powerpc-eabi-gcc
ELF2DOL := $(DEVKITPRO)/tools/bin/elf2dol
MACHDEP := -DGEKKO -mrvl -mcpu=750 -meabi -mhard-float
OPT     ?= -O2
LIBINC  := -I$(DEVKITPRO)/libogc/include -I$(DEVKITPRO)/portlibs/ppc/include
# -fno-strict-aliasing and -ffp-contract=off: what the big-endian build was checked with (state, video and sound hashes
# identical to the PC build; the GCC attribute scalar_storage_order in the patch needs GCC, which devkitPPC is)
COMMON  := $(OPT) -g -fsigned-char -fno-strict-aliasing -ffp-contract=off -w $(MACHDEP) $(LIBINC)
CFLAGS  := -std=gnu11 $(COMMON) -I$(SP)/runtime/include -I$(SP)/src -I$(SP)/src/sound
CXXFLAGS := -std=gnu++20 $(COMMON) -I$(SP)/runtime/include -I$(WIIDIR)
LDFLAGS := -g $(MACHDEP) -L$(DEVKITPRO)/libogc/lib/wii -L$(DEVKITPRO)/portlibs/ppc/lib \
           -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=calloc -Wl,--wrap=realloc
LIBS    := -lfat -lwiiuse -lbte -logc -lm

# the runtime without its video (s32_scene.cpp and gx_sonic.cpp draw instead) and test script and census, with faster sound chips of ours
# (src/sound_chips.c, src/ym3438.c: the same samples, many at a time)
# and without the ROM extraction: the pack is made on a computer
RUNTIME := machine io sound rf5c68 game_data rom_set inflate game sound_cpu
RT_C    := $(addprefix $(SP)/runtime/src/,$(addsuffix .c,$(RUNTIME)))
GAME_C  := $(shell find $(SP)/src -name '*.c' 2>/dev/null)
ifeq ($(strip $(GAME_C)),)
$(error The game is not here yet: run  sh setup.sh  first)
endif
C_OBJS  := $(patsubst $(SP)/%.c,$(OUT)/%.o,$(RT_C) $(GAME_C))
WII_OBJS := $(OUT)/wii/main_sonic.o $(OUT)/wii/wii_audio.o $(OUT)/wii/mem2_c.o $(OUT)/wii/gx_sonic.o $(OUT)/wii/s32_scene.o $(OUT)/wii/sound_chips.o $(OUT)/wii/ym3438.o
OBJS := $(C_OBJS) $(WII_OBJS)

all: $(OUT)/boot.dol
$(C_OBJS): $(OUT)/%.o: $(SP)/%.c
	@mkdir -p $(dir $@) && echo CC $(notdir $<) && $(CC) $(CFLAGS) -MMD -c $< -o $@
$(OUT)/wii/main_sonic.o: src/main_sonic.cpp
	@mkdir -p $(dir $@) && echo CXX $(notdir $<) && $(CXX) $(CXXFLAGS) -MMD -c $< -o $@
$(OUT)/wii/mem2_c.o: src/mem2_c.cpp
	@mkdir -p $(dir $@) && echo CXX $(notdir $<) && $(CXX) $(CXXFLAGS) -MMD -c $< -o $@
$(OUT)/wii/gx_sonic.o $(OUT)/wii/s32_scene.o: $(OUT)/wii/%.o: src/%.cpp
	@mkdir -p $(dir $@) && echo CXX $(notdir $<) && $(CXX) $(CXXFLAGS) -MMD -c $< -o $@
$(OUT)/wii/sound_chips.o $(OUT)/wii/ym3438.o: $(OUT)/wii/%.o: src/%.c
	@mkdir -p $(dir $@) && echo CC $(notdir $<) && $(CC) $(CFLAGS) -O3 -MMD -c $< -o $@
$(OUT)/wii/wii_audio.o: $(WIIDIR)/wii_audio.cpp
	@mkdir -p $(dir $@) && echo CXX $(notdir $<) && $(CXX) $(CXXFLAGS) -MMD -c $< -o $@
$(OUT)/segasonic.elf: $(OBJS)
	@echo LINK && $(CXX) $(LDFLAGS) $(OBJS) $(LIBS) -o $@
$(OUT)/boot.dol: $(OUT)/segasonic.elf
	@$(ELF2DOL) $< $@ && ls -l $@
clean:
	rm -rf $(OUT)
-include $(shell find $(OUT) -name '*.d' 2>/dev/null)
