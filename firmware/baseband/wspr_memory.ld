/* WSPR RX M4 heap guard.
 *
 * The M4 heap is [__heap_base__, __heap_end__): ChibiOS places __main_stack__
 * (0x400), __process_stack__ (WSPR override 0x400, upstream 0x1000), .data and
 * .bss before __heap_base__, so .bss alone does not size the heap.
 *
 * Boot heap demand (ChibiOS heap: 8-byte header + payload rounded to 8 B;
 * payloads below are already multiples of 8):
 *   WSPRRxProcessor                       2152 + 8 =  2160
 *   baseband DMA 8192 x 2 (complex8_t)   16384 + 8 = 16392
 *   channel FIR samples 32 taps x 2 x 4    256 + 8 =   264
 *   channel FIR taps    32 x 4             128 + 8 =   136
 *   USB FIR samples 64 taps x 2 x 4        512 + 8 =   520   (T07 stage)
 *   USB FIR taps        64 x 4             256 + 8 =   264   (T07 stage)
 *   RSSI samples 4 x 400 x 1              1600 + 8 =  1608
 *   RSSI LLI 4 x 16                         64 + 8 =    72
 *   ------------------------------------------------------------------
 *   boot demand                                     21416
 *
 * ARM release (MinSizeRel, FLASH_MB 2/1, non-PRALINE) measured 23132 B
 * of heap, leaving 1716 B above the calculated boot demand.
 *
 * Keep the existing 22968 B link-time floor. With the smaller DMA work
 * buffer it leaves 1552 B above boot demand. Recalculate the demand if
 * the processor size or any boot allocation changes.
 */
ASSERT(__heap_end__ - __heap_base__ >= 22968,
       "WSPR M4 heap below boot demand 21416 + 1552 B reserve")
