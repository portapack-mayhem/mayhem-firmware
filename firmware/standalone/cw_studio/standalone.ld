/* SPDX-License-Identifier: GPL-2.0-or-later
 * The Mayhem loader fixes up aligned 32-bit pointers in this address window.
 * Include zero-initialized state in the file: the loader only copies file bytes.
 */
MEMORY { app (rwx) : ORIGIN = 0xADB10000, LENGTH = 64K }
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
ASSERT(SIZEOF(.image) <= LENGTH(app), "Mayhem standalone image exceeds 64 KiB")
