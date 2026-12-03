ENTRY(_start)

SECTIONS
{
    . = 0x1C4400000;

    .text : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    }

    .rodata : ALIGN(16) {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(16) {
        *(.data .data.*)
    }

    /* Isolated Doom initialized data (snapshotted on boot, restored on every Doom relaunch) */
    . = ALIGN(16);
    __start_doom_data = .;
    doom_data : ALIGN(16) {
        *(doom_data doom_data.*)
        . = ALIGN(16);
    }
    __stop_doom_data = .;

    __image_load_end = .;
    ASSERT((__image_load_end - 0x1C4400000) <= 0x00300000, "LANTERN.TXT exceeds 3 MiB loader cap!")

    . = ALIGN(128);
    __bss_start = .;
    .bss (NOLOAD) : ALIGN(128) {
        *(.bss.audio_ring)
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
    }
    __bss_end = .;

    /* Isolated Doom zero-initialized BSS (zeroed on every Doom relaunch) */
    . = ALIGN(16);
    __start_doom_bss = .;
    doom_bss (NOLOAD) : ALIGN(16) {
        *(doom_bss doom_bss.*)
        . = ALIGN(16);
    }
    __stop_doom_bss = .;

    ASSERT((__stop_doom_bss - 0x1C4400000) <= 0x00400000, "LANTERN.TXT + BSS exceeds 4 MiB slot!")

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame*)
        *(.note*)
        *(.ARM.attributes)
    }
}
