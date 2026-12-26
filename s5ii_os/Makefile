CLANG    := clang
LLD      := ld.lld
OBJCOPY  := llvm-objcopy
OBJDUMP  := llvm-objdump
PYTHON   := python3

DG_DIR   := ../doom/generic/doomgeneric
DOOM_DIR := ../doom/s5ii_doom

TARGET   ?= s5ii
ifeq ($(TARGET),s5iix)
  BUILD        := build_s5iix
  BIN_NAME     := BULBX.TXT
  TARGET_FLAGS := -DLB_TARGET_S5IIX=1
else ifeq ($(TARGET),s5ii)
  BUILD        := build
  BIN_NAME     := BULB.TXT
  TARGET_FLAGS := -DLB_TARGET_S5II=1
else
  $(error Unknown TARGET '$(TARGET)'. Supported: s5ii, s5iix)
endif

TARGET_HDRS := $(wildcard include/target/fw_$(TARGET)_*.h)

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

A64_COMMON_FLAGS := \
    --target=aarch64-none-elf \
    -ffreestanding -nostdlib -nostdinc -fno-builtin -fno-common \
    -mgeneral-regs-only -mstrict-align -mcmodel=small \
    -fno-pie -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables \
    -Os \
    $(TARGET_FLAGS) \
    -DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 \
    -DS5II_NO_FLOAT -DNORMALUNIX -DLINUX \
    -Iinclude -I$(DG_DIR) -I$(DOOM_DIR) -isystem $(DOOM_DIR)/s5ii_libc/include \
    -Wno-unused-variable -Wno-unused-function -Wno-pointer-sign \
    -Wno-format -Wno-sign-compare -Wno-deprecated-non-prototype

A64_KERN_CFLAGS := $(A64_COMMON_FLAGS) -ffunction-sections -fdata-sections
A64_DOOM_CFLAGS := $(A64_COMMON_FLAGS) -ffunction-sections

HOST_COMMON_FLAGS := \
    -O2 -g -fno-common \
    $(TARGET_FLAGS) \
    -DLANTERN_HOST_TEST -DS5II_HOST_TEST \
    -DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 \
    -DS5II_NO_FLOAT -DNORMALUNIX -DLINUX -D_DEFAULT_SOURCE \
    -Iinclude -I$(DG_DIR) -I$(DOOM_DIR) \
    -Wno-unused-variable -Wno-unused-function -Wno-pointer-sign \
    -Wno-format -Wno-sign-compare -Wno-deprecated-non-prototype

KERN_SRCS := \
    runtime/lantern_libc.c \
    kernel/kern_disp.c \
    kernel/kern_disp_own.c \
    kernel/kern_disp_plane.c \
    kernel/kern_input.c \
    kernel/kern_broker.c \
    kernel/kern_instruments.c \
    kernel/kern_raw_codec.c \
    kernel/kern_ltc.c \
    kernel/kern_audio_dsp.c \
    kernel/kern_jpeg.c \
    kernel/s5raw2_codec.c \
    kernel/kern_usb_xhci.c \
    kernel/kern_usb_msc.c \
    kernel/kern_exfat.c \
    kernel/kern_movie.c \
    kernel/kern_ssd.c \
    kernel/kern_raw_rec.c \
    kernel/kern_recipe.c \
    kernel/kern_scan.c \
    kernel/kern_patches.c \
    kernel/kern_modes.c \
    kernel/kern_textmap.c \
    kernel/kern_ringwatch.c \
    kernel/kern_fwerr.c \
    kernel/kern_rcm_trace.c \
    kernel/kern_rcm_test.c \
    kernel/kern_memsurvey.c \
    kernel/kern_flashprobe.c \
    kernel/kern_main.c \
    shell/home_ui.c \
    modules/lantern_scan.c \
    modules/mod_workbench.c \
    modules/mod_inspector.c \
    modules/mod_doom.c \
    modules/mod_settings.c \
    modules/mod_patches.c \
    modules/mod_ssd.c \
    modules/mod_raw.c \
    modules/mod_dprobe.c \
    modules/mod_files.c \
    modules/mod_audio_fx.c \
    modules/mod_comp.c

A64_KERN_OBJS := \
    $(BUILD)/a64/crt0.o \
    $(BUILD)/a64/kern_movie_hooks.o \
    $(BUILD)/a64/kern_down2x_asm.o \
    $(patsubst %.c,$(BUILD)/a64/%.o,$(notdir $(KERN_SRCS)))

A64_DOOM_ISOLATED_OBJS := \
    $(BUILD)/a64_dg/w_file_lantern.o \
    $(BUILD)/a64_dg/s5ii_sound.o \
    $(patsubst %.c,$(BUILD)/a64_dg/%.o,$(DOOM_SRCS))

HOST_KERN_OBJS := \
    $(patsubst %.c,$(BUILD)/host/%.o,$(notdir $(KERN_SRCS))) \
    $(BUILD)/host/lb_ssd.o \
    $(BUILD)/host/lantern_host_test.o

HOST_DOOM_ISOLATED_OBJS := \
    $(BUILD)/host_dg/w_file_lantern.o \
    $(BUILD)/host_dg/s5ii_sound.o \
    $(patsubst %.c,$(BUILD)/host_dg/%.o,$(DOOM_SRCS))

.PHONY: all clean audit test hil scan-test prores-patch verify-patch s5raw-test b15-test lxdump-test memsnap-test sdd1-test s5iix all-targets

all: $(BUILD)/lantern_loader_payload.bin $(BUILD)/lantern_btn_boot_stub.bin $(BUILD)/lantern_warm_boot_stub.bin $(BUILD)/$(BIN_NAME) $(BUILD)/lantern_host_test audit test $(if $(filter s5ii,$(TARGET)),hil,)

s5iix:
	$(MAKE) TARGET=s5iix all
	mkdir -p build
	cp build_s5iix/BULBX.TXT build/BULBX.TXT
	cp build_s5iix/lantern_loader_payload.bin build/lantern_loader_payload_s5iix.bin

all-targets: all s5iix

$(BUILD) $(BUILD)/a64 $(BUILD)/a64_dg $(BUILD)/host $(BUILD)/host_dg:
	mkdir -p $@

# --- T1 volatile ProRes RAW table patch (<= 720 B cave) ---
$(BUILD)/prores_raw_patch.bin: patches/prores_raw_patch.S | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $(BUILD)/prores_raw_patch.o
	$(OBJCOPY) -O binary $(BUILD)/prores_raw_patch.o $@
	@sz=$$(wc -c < $@); echo "prores_raw_patch: $$sz B (cave limit 720 B)"; test $$sz -le 720

prores-patch: $(BUILD)/prores_raw_patch.bin

verify-patch: prores-patch
	$(PYTHON) tools/verify_prores_raw_patch.py
	$(PYTHON) tools/verify_patch_payload.py

s5raw-test:
	$(PYTHON) tools/s5raw_container.py --selftest

lxdump-test:
	$(PYTHON) tools/lxdump_check.py --selftest

memsnap-test:
	$(PYTHON) -I tools/memsnap_diff.py --selftest

b15-test:
	$(PYTHON) tools/test_b15_video_nr_diff.py

# --- Stage-1 Cave Loader (<= 512 B) ---
$(BUILD)/lantern_loader_payload.bin: loader/lantern_loader_payload.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -x assembler-with-cpp $(TARGET_FLAGS) -c $< -o $(BUILD)/loader.o
	@! $(OBJDUMP) -r $(BUILD)/loader.o | grep -q R_AARCH64 || (echo "ERROR: unresolved relocations in loader.o"; exit 1)
	$(OBJCOPY) -O binary $(BUILD)/loader.o $@
	@sz=$$(wc -c < $@); echo "lightbulb_loader($(TARGET)): $$sz B (limit 512 B)"; test $$sz -le 512

# --- Volatile On-Demand AF-ON+DISP SD Boot Stub (<= 512 B) ---
$(BUILD)/lantern_btn_boot_stub.bin: loader/lantern_btn_boot_stub.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -x assembler-with-cpp $(TARGET_FLAGS) -c $< -o $(BUILD)/btn_boot_stub.o
	@! $(OBJDUMP) -r $(BUILD)/btn_boot_stub.o | grep -q R_AARCH64 || (echo "ERROR: unresolved relocations in btn_boot_stub.o"; exit 1)
	$(OBJCOPY) -O binary $(BUILD)/btn_boot_stub.o $@
	@sz=$$(wc -c < $@); echo "lightbulb_btn_boot_stub($(TARGET)): $$sz B (limit 512 B)"; test $$sz -le 512

$(BUILD)/lantern_btn_boot_stub.h: $(BUILD)/lantern_btn_boot_stub.bin
	$(PYTHON) -c "import pathlib; b=pathlib.Path('$<').read_bytes(); pathlib.Path('$@').write_text('static const uint8_t g_lantern_btn_boot_stub[] = {'+','.join(str(x) for x in b)+'};\n')"

# --- Volatile Warm-Resume Stage-1 Auto-Start Stub (<= 1488 B, cave 0x1_0F93_7600) ---
$(BUILD)/lantern_warm_boot_stub.bin: loader/lantern_warm_boot_stub.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -x assembler-with-cpp $(TARGET_FLAGS) -c $< -o $(BUILD)/warm_boot_stub.o
	@! $(OBJDUMP) -r $(BUILD)/warm_boot_stub.o | grep -q R_AARCH64 || (echo "ERROR: unresolved relocations in warm_boot_stub.o"; exit 1)
	$(OBJCOPY) -O binary $(BUILD)/warm_boot_stub.o $@
	@sz=$$(wc -c < $@); echo "lightbulb_warm_boot_stub($(TARGET)): $$sz B (limit 1488 B)"; test $$sz -le 1488

$(BUILD)/lantern_warm_boot_stub.h: $(BUILD)/lantern_warm_boot_stub.bin
	$(PYTHON) -c "import pathlib; b=pathlib.Path('$<').read_bytes(); pathlib.Path('$@').write_text('static const uint8_t g_lantern_warm_boot_stub[] = {'+','.join(str(x) for x in b)+'};\n')"

# --- AArch64 Kernel + Shell + Modules ---
$(BUILD)/a64/crt0.o: runtime/crt0.S | $(BUILD)/a64
	$(CLANG) --target=aarch64-none-elf $(TARGET_FLAGS) -c $< -o $@

$(BUILD)/a64/kern_movie_hooks.o: kernel/kern_movie_hooks.S | $(BUILD)/a64
	$(CLANG) --target=aarch64-none-elf $(TARGET_FLAGS) -c $< -o $@

$(BUILD)/a64/kern_down2x_asm.o: kernel/kern_down2x_asm.S | $(BUILD)/a64
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(BUILD)/a64/lantern_libc.o: runtime/lantern_libc.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_disp.o: kernel/kern_disp.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_disp_own.o: kernel/kern_disp_own.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_disp_plane.o: kernel/kern_disp_plane.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_input.o: kernel/kern_input.c include/*.h $(BUILD)/lantern_btn_boot_stub.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/a64/kern_broker.o: kernel/kern_broker.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_instruments.o: kernel/kern_instruments.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_raw_codec.o: kernel/kern_raw_codec.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -O3 -mcpu=cortex-a53 -c $< -o $@

$(BUILD)/a64/kern_ltc.o: kernel/kern_ltc.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -O3 -mcpu=cortex-a53 -c $< -o $@

$(BUILD)/a64/kern_audio_dsp.o: kernel/kern_audio_dsp.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -O3 -mcpu=cortex-a53 -c $< -o $@

$(BUILD)/a64/kern_jpeg.o: kernel/kern_jpeg.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -O3 -mcpu=cortex-a53 -c $< -o $@

$(BUILD)/a64/s5raw2_codec.o: kernel/s5raw2_codec.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -O3 -mcpu=cortex-a53 -c $< -o $@

$(BUILD)/a64/kern_raw_rec.o: kernel/kern_raw_rec.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -O3 -mcpu=cortex-a53 -c $< -o $@

$(BUILD)/a64/kern_usb_xhci.o: kernel/kern_usb_xhci.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_usb_msc.o: kernel/kern_usb_msc.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_exfat.o: kernel/kern_exfat.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_movie.o: kernel/kern_movie.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_ssd.o: kernel/kern_ssd.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_recipe.o: kernel/kern_recipe.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_scan.o: kernel/kern_scan.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_modes.o: kernel/kern_modes.c kernel/kern_modes_data.h kernel/kern_modes_data_s5iix.h kernel/kern_badge_data.h include/*.h include/target/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_textmap.o: kernel/kern_textmap.c kernel/kern_textmap_data.h kernel/kern_textmap_data_s5iix.h include/*.h include/target/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_fwerr.o: kernel/kern_fwerr.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_ringwatch.o: kernel/kern_ringwatch.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_rcm_trace.o: kernel/kern_rcm_trace.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_rcm_test.o: kernel/kern_rcm_test.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_memsurvey.o: kernel/kern_memsurvey.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_flashprobe.o: kernel/kern_flashprobe.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_patches.o: kernel/kern_patches.c kernel/kern_patches_data_s5iix.h include/*.h include/target/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/lantern_scan.o: modules/lantern_scan.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_main.o: kernel/kern_main.c include/*.h $(BUILD)/lantern_warm_boot_stub.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/a64/home_ui.o: shell/home_ui.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_workbench.o: modules/mod_workbench.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_inspector.o: modules/mod_inspector.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_doom.o: modules/mod_doom.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_settings.o: modules/mod_settings.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_patches.o: modules/mod_patches.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_ssd.o: modules/mod_ssd.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_raw.o: modules/mod_raw.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_dprobe.o: modules/mod_dprobe.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_files.o: modules/mod_files.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_audio_fx.o: modules/mod_audio_fx.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_comp.o: modules/mod_comp.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

# --- AArch64 Isolated Doom Objects ---
$(BUILD)/a64_dg/w_file_lantern.o: modules/w_file_lantern.c include/*.h | $(BUILD)/a64_dg
	$(CLANG) $(A64_DOOM_CFLAGS) -c $< -o $@.tmp
	$(OBJCOPY) --rename-section .data=doom_data --rename-section .bss=doom_bss $@.tmp $@
	rm -f $@.tmp

$(BUILD)/a64_dg/s5ii_sound.o: $(DOOM_DIR)/s5ii_sound.c $(DOOM_DIR)/s5ii_sound.h | $(BUILD)/a64_dg
	$(CLANG) $(A64_DOOM_CFLAGS) -c $< -o $@.tmp
	$(OBJCOPY) --rename-section .data=doom_data --rename-section .bss=doom_bss $@.tmp $@
	rm -f $@.tmp

$(BUILD)/a64_dg/%.o: $(DG_DIR)/%.c | $(BUILD)/a64_dg
	$(CLANG) $(A64_DOOM_CFLAGS) -c $< -o $@.tmp
	$(OBJCOPY) --rename-section .data=doom_data --rename-section .bss=doom_bss $@.tmp $@
	rm -f $@.tmp

$(BUILD)/BULB.elf: $(A64_KERN_OBJS) $(A64_DOOM_ISOLATED_OBJS) linker.ld
	$(LLD) -T linker.ld --gc-sections -Map=$(BUILD)/BULB.map -o $@ $(A64_KERN_OBJS) $(A64_DOOM_ISOLATED_OBJS)

$(BUILD)/$(BIN_NAME): $(BUILD)/BULB.elf
	$(OBJCOPY) -O binary $< $@
	@wc -c $@

# --- Host x86_64 Automated Release Test ---
$(BUILD)/host/lantern_libc.o: runtime/lantern_libc.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_disp.o: kernel/kern_disp.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_disp_own.o: kernel/kern_disp_own.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_disp_plane.o: kernel/kern_disp_plane.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_input.o: kernel/kern_input.c include/*.h $(BUILD)/lantern_btn_boot_stub.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/host/kern_broker.o: kernel/kern_broker.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_instruments.o: kernel/kern_instruments.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_raw_codec.o: kernel/kern_raw_codec.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_ltc.o: kernel/kern_ltc.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_audio_dsp.o: kernel/kern_audio_dsp.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_jpeg.o: kernel/kern_jpeg.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -O3 -c $< -o $@

$(BUILD)/host/s5raw2_codec.o: kernel/s5raw2_codec.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -O3 -c $< -o $@

$(BUILD)/host/kern_raw_rec.o: kernel/kern_raw_rec.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_usb_xhci.o: kernel/kern_usb_xhci.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_usb_msc.o: kernel/kern_usb_msc.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_exfat.o: kernel/kern_exfat.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_movie.o: kernel/kern_movie.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_ssd.o: kernel/kern_ssd.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/lb_ssd.o: linux/lb_ssd.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_recipe.o: kernel/kern_recipe.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_scan.o: kernel/kern_scan.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_modes.o: kernel/kern_modes.c kernel/kern_modes_data.h kernel/kern_modes_data_s5iix.h kernel/kern_badge_data.h include/*.h include/target/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_textmap.o: kernel/kern_textmap.c kernel/kern_textmap_data.h kernel/kern_textmap_data_s5iix.h include/*.h include/target/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_fwerr.o: kernel/kern_fwerr.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_ringwatch.o: kernel/kern_ringwatch.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_rcm_trace.o: kernel/kern_rcm_trace.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_rcm_test.o: kernel/kern_rcm_test.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_memsurvey.o: kernel/kern_memsurvey.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_flashprobe.o: kernel/kern_flashprobe.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_patches.o: kernel/kern_patches.c kernel/kern_patches_data_s5iix.h include/*.h include/target/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/lantern_scan.o: modules/lantern_scan.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_main.o: kernel/kern_main.c include/*.h $(BUILD)/lantern_warm_boot_stub.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/host/home_ui.o: shell/home_ui.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_workbench.o: modules/mod_workbench.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_inspector.o: modules/mod_inspector.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_doom.o: modules/mod_doom.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_settings.o: modules/mod_settings.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_patches.o: modules/mod_patches.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_ssd.o: modules/mod_ssd.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_raw.o: modules/mod_raw.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_dprobe.o: modules/mod_dprobe.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_files.o: modules/mod_files.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_audio_fx.o: modules/mod_audio_fx.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_comp.o: modules/mod_comp.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/lantern_host_test.o: host_test/lantern_host_test.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host_dg/w_file_lantern.o: modules/w_file_lantern.c include/*.h | $(BUILD)/host_dg
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@.tmp
	$(OBJCOPY) --rename-section .data=doom_data --rename-section .bss=doom_bss $@.tmp $@
	rm -f $@.tmp

$(BUILD)/host_dg/s5ii_sound.o: $(DOOM_DIR)/s5ii_sound.c $(DOOM_DIR)/s5ii_sound.h | $(BUILD)/host_dg
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@.tmp
	$(OBJCOPY) --rename-section .data=doom_data --rename-section .bss=doom_bss $@.tmp $@
	rm -f $@.tmp

$(BUILD)/host_dg/%.o: $(DG_DIR)/%.c | $(BUILD)/host_dg
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@.tmp
	$(OBJCOPY) --rename-section .data=doom_data --rename-section .bss=doom_bss $@.tmp $@
	rm -f $@.tmp

$(BUILD)/lantern_host_test: $(HOST_KERN_OBJS) $(HOST_DOOM_ISOLATED_OBJS)
	$(CLANG) -o $@ $(HOST_KERN_OBJS) $(HOST_DOOM_ISOLATED_OBJS) -lm

$(BUILD)/host/scan_host_test: modules/lantern_scan.c host_test/scan_host_test.c include/lantern_scan.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -o $@ modules/lantern_scan.c host_test/scan_host_test.c

scan-test: $(BUILD)/host/scan_host_test
	./$(BUILD)/host/scan_host_test

audit: $(BUILD)/$(BIN_NAME) $(BUILD)/lantern_loader_payload.bin
	$(PYTHON) tools/verify_layout.py --build-dir $(BUILD) --bin-name $(BIN_NAME)

# Changes to a body profile also affect code that includes it indirectly.
$(A64_KERN_OBJS) $(HOST_KERN_OBJS): $(TARGET_HDRS)

test: $(BUILD)/lantern_host_test
	./$(BUILD)/lantern_host_test ../doom/freedoom1.wad

hil: $(BUILD)/$(BIN_NAME) $(BUILD)/lantern_loader_payload.bin $(BUILD)/lantern_host_test
	$(PYTHON) tools/hil_test.py

clean:
	rm -rf $(BUILD)

.PHONY: ssd-helper
ssd-helper: $(BUILD)/lb-ssd $(BUILD)/ssd-session.sh

$(BUILD)/ssd-session.sh: linux/ssd-session.sh | $(BUILD)/a64
	sh -n $<
	cp $< $@

$(BUILD)/lb-ssd: linux/lb_ssd.c include/lb_ssd.h include/lantern_mem.h include/lantern_raw.h | $(BUILD)/a64
	$(CLANG) --target=aarch64-linux-gnu -ffreestanding -fno-stack-protector -static \
	    -nostdlib -fuse-ld=lld -O2 -Iinclude -mstrict-align -Wl,-e,_start $< -o $@

sdd1-test: linux/lb_sdd1_test.c linux/lb_sdd1_bridge.c linux/lb_sdd_abi.h | $(BUILD)
	$(CLANG) -O2 -Wall -Wextra -Ilinux $< -o $(BUILD)/lb_sdd1_test
	./$(BUILD)/lb_sdd1_test $${LB_MOV_FIXTURE:+"$$LB_MOV_FIXTURE"}

# Use a configured kernel build tree matching the target. Keep the
# development module separate from the RTOS payload and source tree.
.PHONY: sdd1-module
sdd1-module: linux/slot2-session.sh | $(BUILD)
	@test -n "$(KDIR)" || { echo "Set KDIR to a configured Linux build tree"; exit 1; }
	mkdir -p $(BUILD)/sdd1
	sh -n linux/slot2-session.sh
	cp linux/slot2-session.sh $(BUILD)/sdd1/
	cp linux/Kbuild linux/lb_sdd1_bridge.c linux/lb_sdd_abi.h $(BUILD)/sdd1/
	$(MAKE) -C "$(KDIR)" M="$(abspath $(BUILD)/sdd1)" modules

# ---------------------------------------------------------------------------
# Standalone whole-RAM-to-SD dumpers for DC-S5 II (3.7), DC-S5 IIX (2.7), DC-S9 (2.1)
# ---------------------------------------------------------------------------
DUMP_DIR     := dump_tool
DUMP_BUILD   := $(DUMP_DIR)/build
DUMP_A64_CF  := --target=aarch64-none-elf -ffreestanding -nostdlib -fno-builtin \
                -fno-common -fno-strict-aliasing -mgeneral-regs-only -mstrict-align \
                -mcmodel=small -fno-pie -fno-pic -fno-stack-protector \
                -fno-asynchronous-unwind-tables -Oz -flto -ffunction-sections \
                -fdata-sections -Wall -Wextra

.PHONY: dump-payloads dump-test

$(DUMP_BUILD):
	mkdir -p $(DUMP_BUILD)

$(DUMP_BUILD)/ram_dump_core.o: $(DUMP_DIR)/ram_dump_core.c $(DUMP_DIR)/ram_dump_core.h | $(DUMP_BUILD)
	$(CLANG) $(DUMP_A64_CF) -c $< -o $@

$(DUMP_BUILD)/s5ii_entry.o: $(DUMP_DIR)/s5ii_ram_dump_entry.S | $(DUMP_BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(DUMP_BUILD)/s5ii_backend.o: $(DUMP_DIR)/s5ii_ram_dump_backend.c $(DUMP_DIR)/ram_dump_core.h | $(DUMP_BUILD)
	$(CLANG) $(DUMP_A64_CF) -c $< -o $@

$(DUMP_BUILD)/s5ii_ram_dump.elf: $(DUMP_BUILD)/s5ii_entry.o $(DUMP_BUILD)/s5ii_backend.o $(DUMP_BUILD)/ram_dump_core.o $(DUMP_DIR)/s5iix_ram_dump.ld
	$(LLD) -nostdlib --gc-sections -T $(DUMP_DIR)/s5iix_ram_dump.ld \
	    $(DUMP_BUILD)/s5ii_entry.o $(DUMP_BUILD)/s5ii_backend.o $(DUMP_BUILD)/ram_dump_core.o -o $@

$(DUMP_BUILD)/s5ii_ram_dump.bin: $(DUMP_BUILD)/s5ii_ram_dump.elf
	$(OBJCOPY) -O binary $< $@

$(DUMP_BUILD)/s5iix_entry.o: $(DUMP_DIR)/s5iix_ram_dump_entry.S | $(DUMP_BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(DUMP_BUILD)/s5iix_backend.o: $(DUMP_DIR)/s5iix_ram_dump_backend.c $(DUMP_DIR)/ram_dump_core.h | $(DUMP_BUILD)
	$(CLANG) $(DUMP_A64_CF) -c $< -o $@

$(DUMP_BUILD)/s5iix_ram_dump.elf: $(DUMP_BUILD)/s5iix_entry.o $(DUMP_BUILD)/s5iix_backend.o $(DUMP_BUILD)/ram_dump_core.o $(DUMP_DIR)/s5iix_ram_dump.ld
	$(LLD) -nostdlib --gc-sections -T $(DUMP_DIR)/s5iix_ram_dump.ld \
	    $(DUMP_BUILD)/s5iix_entry.o $(DUMP_BUILD)/s5iix_backend.o $(DUMP_BUILD)/ram_dump_core.o -o $@

$(DUMP_BUILD)/s5iix_ram_dump.bin: $(DUMP_BUILD)/s5iix_ram_dump.elf
	$(OBJCOPY) -O binary $< $@

$(DUMP_BUILD)/s9_entry.o: $(DUMP_DIR)/s9_ram_dump_entry.S | $(DUMP_BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(DUMP_BUILD)/s9_backend.o: $(DUMP_DIR)/s9_ram_dump_backend.c $(DUMP_DIR)/ram_dump_core.h | $(DUMP_BUILD)
	$(CLANG) $(DUMP_A64_CF) -c $< -o $@

$(DUMP_BUILD)/s9_ram_dump.elf: $(DUMP_BUILD)/s9_entry.o $(DUMP_BUILD)/s9_backend.o $(DUMP_BUILD)/ram_dump_core.o $(DUMP_DIR)/s9_ram_dump.ld
	$(LLD) -nostdlib --gc-sections -T $(DUMP_DIR)/s9_ram_dump.ld \
	    $(DUMP_BUILD)/s9_entry.o $(DUMP_BUILD)/s9_backend.o $(DUMP_BUILD)/ram_dump_core.o -o $@

$(DUMP_BUILD)/s9_ram_dump.bin: $(DUMP_BUILD)/s9_ram_dump.elf
	$(OBJCOPY) -O binary $< $@

dump-payloads: $(DUMP_BUILD)/s5ii_ram_dump.bin $(DUMP_BUILD)/s5iix_ram_dump.bin $(DUMP_BUILD)/s9_ram_dump.bin
	$(PYTHON) $(DUMP_DIR)/audit_dump_payloads.py
	$(PYTHON) $(DUMP_DIR)/gen_studio_payloads.py

$(DUMP_BUILD)/test_ram_dump_core: $(DUMP_DIR)/ram_dump_core.c $(DUMP_DIR)/test_ram_dump_core.c $(DUMP_DIR)/ram_dump_core.h | $(DUMP_BUILD)
	$(CLANG) -O2 -Wall -Wextra -Werror $(DUMP_DIR)/ram_dump_core.c $(DUMP_DIR)/test_ram_dump_core.c -o $@

dump-test: dump-payloads $(DUMP_BUILD)/test_ram_dump_core
	rm -rf $(DUMP_BUILD)/mock_sd $(DUMP_BUILD)/mock_out
	mkdir -p $(DUMP_BUILD)/mock_sd
	./$(DUMP_BUILD)/test_ram_dump_core $(DUMP_BUILD)/mock_sd
	$(PYTHON) tools/instruments/rtdump_assemble.py $(DUMP_BUILD)/mock_sd $(DUMP_BUILD)/mock_out/assembled
	$(PYTHON) $(DUMP_DIR)/test_ram_dump.py
