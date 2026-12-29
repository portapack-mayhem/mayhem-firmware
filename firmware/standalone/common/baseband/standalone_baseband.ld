/*
 * Linker script for standalone Cortex-M4 baseband images (.ppbb).
 *
 * Defaults (40 KiB code in Local SRAM Bank 2, 56 KiB RAM in Local SRAM Bank 1)
 * fit identically on both HackRF One (LPC4320) and HackRF Pro / Praline (LPC4330),
 * leaving the top 32 KiB of Bank 1 (below shared_memory on HackRF One) for the
 * standalone M0 application.
 */

__main_stack_size__ = 0x0400;
PROVIDE(__process_stack_size__ = 0x0800);

MEMORY
{
    /* Local SRAM Bank 2 @ 0x10080000, shadowed to 0x00000000 via M4MEMMAP */
    flash (rx) : org = 0x00000000, len = STANDALONE_BB_FLASH_LEN

    /* Local SRAM Bank 1 @ 0x10000000 (below the standalone M0 app image) */
    ram  (rwx) : org = 0x10000000, len = STANDALONE_BB_RAM_LEN
}

__ram_start__ = ORIGIN(ram);
__ram_size__  = LENGTH(ram);
__ram_end__   = __ram_start__ + __ram_size__;

ENTRY(ResetHandler)

SECTIONS
{
    . = 0;
    _text = .;

    startup : ALIGN(16) SUBALIGN(16)
    {
        KEEP(*(vectors))
    } > flash

    constructors : ALIGN(4) SUBALIGN(4)
    {
        PROVIDE(__init_array_start = .);
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        PROVIDE(__init_array_end = .);
    } > flash

    destructors : ALIGN(4) SUBALIGN(4)
    {
        PROVIDE(__fini_array_start = .);
        KEEP(*(.fini_array))
        KEEP(*(SORT(.fini_array.*)))
        PROVIDE(__fini_array_end = .);
    } > flash

    .text : ALIGN(4) SUBALIGN(4)
    {
        *(.text.startup.*)
        *(.text)
        *(.text.*)
        *(.rodata)
        *(.rodata.*)
        *(.glue_7t)
        *(.glue_7)
        *(.gcc*)
    } > flash

    .ARM.extab :
    {
        *(.ARM.extab* .gnu.linkonce.armextab.*)
    } > flash

    .ARM.exidx :
    {
        PROVIDE(__exidx_start = .);
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        PROVIDE(__exidx_end = .);
    } > flash

    .eh_frame_hdr :
    {
        *(.eh_frame_hdr)
    } > flash

    .eh_frame : ONLY_IF_RO
    {
        *(.eh_frame)
    } > flash

    .textalign : ONLY_IF_RO
    {
        . = ALIGN(8);
    } > flash

    . = ALIGN(4);
    _etext = .;
    _textdata = _etext;

    .stacks :
    {
        . = ALIGN(8);
        __main_stack_base__ = .;
        . += __main_stack_size__;
        . = ALIGN(8);
        __main_stack_end__ = .;
        __process_stack_base__ = .;
        __main_thread_stack_base__ = .;
        . += __process_stack_size__;
        . = ALIGN(8);
        __process_stack_end__ = .;
        __main_thread_stack_end__ = .;
    } > ram

    .data ALIGN(4) : AT (_textdata)
    {
        . = ALIGN(4);
        PROVIDE(_data = .);
        *(.data)
        *(.data.*)
        *(.ramtext)
        . = ALIGN(4);
        PROVIDE(_edata = .);
    } > ram

    _textend = LOADADDR(.data) + SIZEOF(.data);

    .bss ALIGN(4) : ALIGN(4)
    {
        . = ALIGN(4);
        PROVIDE(_bss_start = .);
        *(.bss)
        *(.bss.*)
        *(COMMON)
        . = ALIGN(4);
        PROVIDE(_bss_end = .);
    } > ram
}

PROVIDE(end = .);
_end          = .;
__heap_base__ = _end;
__heap_end__  = __ram_end__;
