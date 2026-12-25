/*
 * Based on Jens Bauer's Cortex-M0 LZ4 decoder (Public Domain), extended with
 * external dictionary support (including matches straddling the dictionary-to-
 * output boundary) and an explicit end-of-block check after literals.
 *
 * void unlz4_dict(const void* src, void* dst, uint32_t len, const void* dict_end)
 *   r0 = src       (compressed LZ4 block)
 *   r1 = dst       (destination buffer)
 *   r2 = len       (compressed block length in bytes)
 *   r3 = dict_end  (one past the last byte of the uncompressed dictionary)
 */

                    .syntax             unified
                    .cpu                cortex-m0
                    .thumb

                    .func               unlz4_dict
                    .global             unlz4_dict
                    .type               unlz4_dict,%function

                    .thumb_func
unlz4_dict:         push                {r3-r7,lr}          /* [sp, #0] = dict_end; save r4-r7, lr */
                    adds                r5,r0,r2            /* r5 = src_end */
                    movs                r7,r1               /* r7 = dst_start */
                    cmp                 r0,r5               /* empty block? */
                    bhs                 done

getToken:           ldrb                r6,[r0]             /* get token */
                    adds                r0,r0,#1            /* advance source pointer */
                    lsrs                r4,r6,#4            /* literal length = token >> 4 */
                    beq                 checkEnd            /* jump if no literals */
                    bl                  getLength           /* extend literal length if 15 */
                    movs                r2,r0               /* r2 = literal source */
                    bl                  copyData            /* copy literals (r2=src, r1=dst, r4=len) */
                    movs                r0,r2               /* update source pointer */

checkEnd:           cmp                 r0,r5               /* last sequence ends after literals */
                    bhs                 done

getOffset:          ldrb                r2,[r0,#0]          /* offset low byte */
                    ldrb                r3,[r0,#1]          /* offset high byte */
                    lsls                r3,r3,#8
                    orrs                r2,r3               /* r2 = 16-bit match offset (preserved across getLength) */
                    adds                r0,r0,#2            /* advance source pointer */
                    lsls                r4,r6,#28           /* match length base = token & 0x0f */
                    lsrs                r4,r4,#28
                    bl                  getLength           /* extend match length if 15 (clobbers r3 only) */
                    adds                r4,r4,#4            /* minimum match length is 4 bytes */

                    subs                r3,r1,r7            /* r3 = dst_pos = dst - dst_start */
                    cmp                 r2,r3               /* offset <= dst_pos? */
                    bls                 inDst               /* fast path: match starts in dst */

                    /* Match starts in the dictionary: dict_avail = offset - dst_pos */
                    subs                r3,r2,r3            /* r3 = dict_avail (> 0) */
                    ldr                 r2,[sp,#0]          /* r2 = dict_end */
                    subs                r2,r2,r3            /* r2 = dict_end - dict_avail */
                    cmp                 r4,r3               /* match_len <= dict_avail? */
                    bls                 copyMatch           /* yes: entire match is inside dict */

                    /* Straddling match: copy dict_avail bytes from dict, then rest from dst_start */
                    subs                r6,r4,r3            /* r6 = remaining len (token no longer needed) */
                    movs                r4,r3               /* r4 = dict_avail */
                    bl                  copyData            /* copy dict part */
                    movs                r2,r7               /* r2 = dst_start */
                    movs                r4,r6               /* r4 = remaining len */
                    b                   copyMatch

inDst:              subs                r2,r1,r2            /* r2 = dst - offset */

copyMatch:          bl                  copyData            /* copy match data (r2=src, r1=dst, r4=len) */
                    cmp                 r0,r5               /* reached end of compressed data? */
                    blo                 getToken            /* if not, go get next token */

done:               pop                 {r3-r7,pc}          /* restore and return */

                    .thumb_func
getLength:          cmp                 r4,#0x0f            /* if length is 15, more length bytes follow */
                    bne                 gotLength

getLengthLoop:      ldrb                r3,[r0]             /* read another byte */
                    adds                r0,r0,#1            /* advance source pointer */
                    adds                r4,r4,r3            /* add byte to length */
                    cmp                 r3,#0xff            /* more bytes if 255 */
                    beq                 getLengthLoop
gotLength:          bx                  lr

                    .thumb_func
copyData:           rsbs                r4,r4,#0            /* index = -length */
                    subs                r2,r2,r4            /* point to end of source */
                    subs                r1,r1,r4            /* point to end of destination */

copyDataLoop:       ldrb                r3,[r2,r4]          /* read byte from source_end[-index] */
                    strb                r3,[r1,r4]          /* store byte in destination_end[-index] */
                    adds                r4,r4,#1            /* increment index */
                    bne                 copyDataLoop        /* keep going until index wraps to 0 */
                    bx                  lr
                    .size               unlz4_dict,.-unlz4_dict
                    .endfunc
