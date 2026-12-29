/* SPDX-License-Identifier: GPL-2.0-or-later
 * Default linker script for standalone Cortex-M0 apps (.ppmp).
 * Up to 128 KiB cap (exact HackRF One 88 KiB / Pro 128 KiB Bank 1 + M4 RAM
 * fit is verified at load time by the firmware loader).
 */
MEMORY { app (rwx) : ORIGIN = 0xADB10000, LENGTH = 128K }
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
ASSERT(SIZEOF(.image) <= LENGTH(app), "Standalone app exceeds 128 KiB budget")
