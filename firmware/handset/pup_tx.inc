/* Synchronous PUP transmit. Set r7=0x20019 and supply r12 (word, MSB
 * first) or r0 (byte, LSB first on the wire). Clobbers r0-r2, r11, lr. */
send32:
        mov     r11, lr
        mov     r0, r12, lsr #24
        bl      send
        mov     r0, r12, lsr #16
        bl      send
        mov     r0, r12, lsr #8
        bl      send
        mov     r0, r12
        bl      send
        bx      r11
send:
        mov     r2, #8
low:
        ldrb    r1, [r7]
        tst     r1, #0x40
        bne     low
        mov     r1, r0, lsl #7
        strb    r1, [r7]
        mov     r0, r0, lsr #1
high:
        ldrb    r1, [r7]
        tst     r1, #0x40
        beq     high
        subs    r2, r2, #1
        bne     low
        ldrb    r1, [r7, #1]     @ consume the simultaneously received byte
        bx      lr
