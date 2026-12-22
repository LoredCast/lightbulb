ENTRY(_start)

SECTIONS {
    . = 0x11E5AA400;
    .text : {
        *(.text.entry)
        *(.text*)
    }
    .rodata : ALIGN(8) {
        *(.rodata*)
    }
    .data : ALIGN(8) {
        *(.data*)
    }
    /DISCARD/ : {
        *(.comment*)
        *(.eh_frame*)
        *(.note*)
        *(.bss*)
        *(COMMON)
    }
}
