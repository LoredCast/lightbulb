CLANG    := clang
LLD      := ld.lld
OBJCOPY  := llvm-objcopy
OBJDUMP  := llvm-objdump
READELF  := llvm-readelf

DG_DIR   := ../generic/doomgeneric
BUILD    := build

# Core Doom sources (excluding platform backends; replacing w_file_stdc & i_sound with S5 II backends)
DOOM_SRCS := \
    dummy.c am_map.c doomdef.c doomstat.c dstrings.c d_event.c d_items.c \
    d_iwad.c d_loop.c d_main.c d_mode.c d_net.c f_finale.c f_wipe.c g_game.c \
    hu_lib.c hu_stuff.c info.c i_cdmus.c i_endoom.c i_joystick.c i_scale.c \
    i_system.c i_timer.c memio.c m_argv.c m_bbox.c m_cheat.c \
    m_config.c m_controls.c m_fixed.c m_menu.c m_misc.c m_random.c \
    p_ceilng.c p_doors.c p_enemy.c p_floor.c p_inter.c p_lights.c p_map.c \
    p_maputl.c p_mobj.c p_plats.c p_pspr.c p_saveg.c p_setup.c p_sight.c \
    p_spec.c p_switch.c p_telept.c p_tick.c p_user.c r_bsp.c r_data.c \
    r_draw.c r_main.c r_plane.c r_segs.c r_sky.c r_things.c sha1.c sounds.c \
    statdump.c st_lib.c st_stuff.c s_sound.c tables.c v_video.c wi_stuff.c \
    w_checksum.c w_file.c w_main.c w_wad.c z_zone.c i_input.c i_video.c \
    doomgeneric.c

# Bare-metal AArch64 flags: zero FP/NEON, strict align, freestanding, no host libc
AARCH64_CFLAGS := \
    --target=aarch64-none-elf \
    -ffreestanding -nostdlib -nostdinc -fno-builtin \
    -mgeneral-regs-only -mstrict-align -mcmodel=small \
    -fno-pie -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables \
    -ffunction-sections -fdata-sections -Os \
    -DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 \
    -DS5II_NO_FLOAT -DNORMALUNIX -DLINUX \
    -I. -I$(DG_DIR) -isystem s5ii_libc/include \
    -Wno-unused-variable -Wno-unused-function -Wno-pointer-sign \
    -Wno-format -Wno-sign-compare -Wno-deprecated-non-prototype

HOST_CFLAGS := \
    -O2 -g \
    -DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 \
    -DS5II_HOST_TEST -DS5II_NO_FLOAT -DNORMALUNIX -DLINUX -D_DEFAULT_SOURCE \
    -I. -I$(DG_DIR) \
    -Wno-unused-variable -Wno-unused-function -Wno-pointer-sign \
    -Wno-format -Wno-sign-compare -Wno-deprecated-non-prototype

A64_DOOM_OBJS := $(patsubst %.c,$(BUILD)/a64_dg/%.o,$(DOOM_SRCS))
A64_PORT_OBJS := \
    $(BUILD)/a64/crt0.o \
    $(BUILD)/a64/s5ii_libc.o \
    $(BUILD)/a64/w_file_s5ii.o \
    $(BUILD)/a64/s5ii_sound.o \
    $(BUILD)/a64/doomgeneric_s5ii.o

HOST_DOOM_OBJS := $(patsubst %.c,$(BUILD)/host_dg/%.o,$(DOOM_SRCS))
HOST_PORT_OBJS := \
    $(BUILD)/host/w_file_s5ii.o \
    $(BUILD)/host/s5ii_sound.o \
    $(BUILD)/host/doomgeneric_s5ii.o \
    $(BUILD)/host/host_test.o

.PHONY: all clean host_test a64 loaders

all: loaders $(BUILD)/DOOMTEST.TXT $(BUILD)/INPUTSCAN.TXT $(BUILD)/EVTSCAN.TXT $(BUILD)/DOOM.TXT $(BUILD)/host_test

$(BUILD) $(BUILD)/a64 $(BUILD)/a64_dg $(BUILD)/host $(BUILD)/host_dg:
	mkdir -p $@

# --- Stage-1 Cave Loaders ---
loaders: $(BUILD)/s5ii_m6_doom_loader_payload.bin $(BUILD)/s5ii_m6_doom_run_payload.bin

$(BUILD)/s5ii_m6_doom_loader_payload.bin: loader/s5ii_m6_doom_loader_payload.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $(BUILD)/loader.o
	$(OBJCOPY) -O binary $(BUILD)/loader.o $@
	@sz=$$(wc -c < $@); echo "loader: $$sz B (limit 512 B)"; test $$sz -le 512

$(BUILD)/s5ii_m6_doom_run_payload.bin: loader/s5ii_m6_doom_run_payload.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $(BUILD)/run.o
	$(OBJCOPY) -O binary $(BUILD)/run.o $@
	@wc -c $@

# --- AArch64 C Smoke Test (DOOMTEST.TXT) ---
$(BUILD)/a64/crt0.o: crt0.S | $(BUILD)/a64
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(BUILD)/a64/smoke_test.o: smoke_test.c s5ii_runtime.h | $(BUILD)/a64
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/DOOMTEST.elf: $(BUILD)/a64/crt0.o $(BUILD)/a64/smoke_test.o linker.ld
	$(LLD) -T linker.ld --gc-sections -o $@ $(BUILD)/a64/crt0.o $(BUILD)/a64/smoke_test.o

$(BUILD)/DOOMTEST.TXT: $(BUILD)/DOOMTEST.elf
	$(OBJCOPY) -O binary $< $@
	@wc -c $@

# --- AArch64 Hardware Button/Dial Scanner (INPUTSCAN.TXT) ---
$(BUILD)/a64/input_scan.o: input_scan.c s5ii_runtime.h | $(BUILD)/a64
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/INPUTSCAN.elf: $(BUILD)/a64/crt0.o $(BUILD)/a64/s5ii_libc.o $(BUILD)/a64/input_scan.o linker.ld
	$(LLD) -T linker.ld --gc-sections -o $@ $(BUILD)/a64/crt0.o $(BUILD)/a64/s5ii_libc.o $(BUILD)/a64/input_scan.o

$(BUILD)/INPUTSCAN.TXT: $(BUILD)/INPUTSCAN.elf
	$(OBJCOPY) -O binary $< $@
	@wc -c $@

# --- AArch64 TSK4302 Event Sniffer (EVTSCAN.TXT) ---
$(BUILD)/a64/evt_scan_hooks.o: evt_scan_hooks.S | $(BUILD)/a64
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(BUILD)/a64/evt_scan.o: evt_scan.c s5ii_runtime.h | $(BUILD)/a64
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/EVTSCAN.elf: $(BUILD)/a64/crt0.o $(BUILD)/a64/s5ii_libc.o $(BUILD)/a64/evt_scan_hooks.o $(BUILD)/a64/evt_scan.o linker.ld
	$(LLD) -T linker.ld --gc-sections -o $@ $(BUILD)/a64/crt0.o $(BUILD)/a64/s5ii_libc.o $(BUILD)/a64/evt_scan_hooks.o $(BUILD)/a64/evt_scan.o

$(BUILD)/EVTSCAN.TXT: $(BUILD)/EVTSCAN.elf
	$(OBJCOPY) -O binary $< $@
	@wc -c $@

# --- AArch64 Full Freedoom Binary (DOOM.TXT) ---
$(BUILD)/a64/s5ii_libc.o: s5ii_libc/s5ii_libc.c s5ii_runtime.h | $(BUILD)/a64
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/a64/w_file_s5ii.o: w_file_s5ii.c s5ii_runtime.h | $(BUILD)/a64
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/a64/s5ii_sound.o: s5ii_sound.c s5ii_sound.h | $(BUILD)/a64
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/a64/doomgeneric_s5ii.o: doomgeneric_s5ii.c s5ii_runtime.h s5ii_palette.h | $(BUILD)/a64
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/a64_dg/%.o: $(DG_DIR)/%.c | $(BUILD)/a64_dg
	$(CLANG) $(AARCH64_CFLAGS) -c $< -o $@

$(BUILD)/DOOM.elf: $(A64_PORT_OBJS) $(A64_DOOM_OBJS) linker.ld
	$(LLD) -T linker.ld --gc-sections -Map=$(BUILD)/DOOM.map -o $@ $(A64_PORT_OBJS) $(A64_DOOM_OBJS)

$(BUILD)/DOOM.TXT: $(BUILD)/DOOM.elf
	$(OBJCOPY) -O binary $< $@
	@wc -c $@

# --- Host x86_64 Verification Binary ---
$(BUILD)/host/w_file_s5ii.o: w_file_s5ii.c s5ii_runtime.h | $(BUILD)/host
	$(CLANG) $(HOST_CFLAGS) -c $< -o $@

$(BUILD)/host/s5ii_sound.o: s5ii_sound.c s5ii_sound.h | $(BUILD)/host
	$(CLANG) $(HOST_CFLAGS) -c $< -o $@

$(BUILD)/host/doomgeneric_s5ii.o: doomgeneric_s5ii.c s5ii_runtime.h s5ii_palette.h | $(BUILD)/host
	$(CLANG) $(HOST_CFLAGS) -c $< -o $@

$(BUILD)/host/host_test.o: host_test.c s5ii_runtime.h s5ii_palette.h s5ii_sound.h | $(BUILD)/host
	$(CLANG) $(HOST_CFLAGS) -c $< -o $@

$(BUILD)/host_dg/%.o: $(DG_DIR)/%.c | $(BUILD)/host_dg
	$(CLANG) $(HOST_CFLAGS) -c $< -o $@

$(BUILD)/host_test: $(HOST_PORT_OBJS) $(HOST_DOOM_OBJS)
	$(CLANG) -o $@ $(HOST_PORT_OBJS) $(HOST_DOOM_OBJS) -lm

clean:
	rm -rf $(BUILD)
