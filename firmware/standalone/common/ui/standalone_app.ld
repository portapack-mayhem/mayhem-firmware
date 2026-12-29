/* SPDX-License-Identifier: GPL-2.0-or-later
 * Default linker script for standalone Cortex-M0 apps (.ppmp) paired with a
 * standalone Cortex-M4 baseband (.ppbb). 32 KiB cap leaves >= 56 KiB M4 RAM
 * on HackRF One and >= 96 KiB on HackRF Pro.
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
ASSERT(SIZEOF(.image) <= LENGTH(app), "Standalone app exceeds 32 KiB budget")
