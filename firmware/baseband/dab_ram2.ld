/*
 * Added to LPC43xx_M4.ld for the DAB image alone.
 *
 * The top 7,984 bytes of the 64 KiB m4_code region in Local SRAM bank 2, for
 * the buffers proc_dab.cpp places in .ram2 to keep them off bank 1, which the
 * DMA ring competes for (7,976 bytes of them). NOLOAD: startup neither loads
 * nor clears it. Cut from 8.5 KiB, then 8 KiB, to give the code its bytes.
 */
MEMORY
{
    ram2 (rwx) : org = 0x1008E0D0, len = 0x1F30
}

SECTIONS
{
    .ram2 (NOLOAD) : ALIGN(4)
    {
        *(.ram2)
        *(.ram2.*)
    } > ram2
}

/* 'flash' is bank 2 seen at 0, so the image must end below ram2's offset. */
ASSERT(_textend <= ORIGIN(ram2) - 0x10080000, "DAB image runs into .ram2")
