/* SPDX-License-Identifier: GPL-2.0-or-later
 * The Mayhem loader relocates aligned 32-bit pointers in 0xADB10000..0xADB1FFFF.
 * Include zero-initialized state in the binary: the loader copies file bytes only.
 */
MEMORY { app (rwx) : ORIGIN = 0xADB10000, LENGTH = 32K }
ENTRY(_standalone_application_information)
SECTIONS {
    .image : ALIGN(4) {
        KEEP(*(.standalone_application_information))
        *(.text .text.*)
        *(.rodata .rodata.*)
        *(.data .data.*)
        . = ALIGN(4);
        *(.bss .bss.* COMMON)
        BYTE(0)
        . = ALIGN(4);
    } > app
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .eh_frame* .comment .note*) }
}
ASSERT(SIZEOF(.image) <= LENGTH(app), "Standalone WFM app exceeds 32 KiB budget")
