/* NSM-3, MAD2 + 28F160C3-T. Run only from external SRAM at address 0.
 * Input: two patched big-endian byte addresses. PUP remains in sync mode.
 * Output: "DR32", then [address, 4096 flash bytes, CRC32] per record.
 * DR32/33 store only to PUP STATUS and the volatile pin mux.
 * Optional DR34 also uses a private stack and the 8210 display.
 */
.syntax unified
.cpu arm7tdmi
.arm
.ifdef LCD_READER
.section .start,"ax"
.else
.section .text
.endif
.global entry
.word entry
first: .word 0x200000
limit: .word 0x201000
.ifdef FAMILY_LIMIT
 .ifdef LCD_READER
magic: .ascii "DR34"
.global lcd_info
lcd_info: .word 0
 .else
magic: .ascii "DR33"
 .endif
.else
magic: .ascii "DR32"
        .equ FAMILY_LIMIT, 0x400000
        .equ MUX_MASK, 4
.endif
.org 0x20
entry:
        mov     r7, #0x20000
        ldrb    r10, [r7, #0x73]
        bic     r0, r10, #MUX_MASK
        strb    r0, [r7, #0x73]
        ldrb    r0, [r7, #0x73]
        add     r7, r7, #0x19
        tst     r0, #MUX_MASK
        bne     stop
        ldr     r4, first
        ldr     r9, limit
        cmp     r4, #0x200000
        blo     stop
        cmp     r9, #FAMILY_LIMIT
        bhi     stop
        cmp     r4, r9
        bhs     stop
        orr     r0, r4, r9
        movs    r0, r0, lsl #20
        bne     stop
        mov     r8, #0x200       @ CRC lookup table appended by host
.ifdef LCD_READER
        mov     sp, #0xf000
        mov     r6, #0
        bl      display
.endif
        ldr     r12, magic
        bl      send32
block:
        mov     r12, r4
        bl      send32
        mov     r5, #4096
        mvn     r3, #0
next_byte:
        ldrb    r0, [r4], #1
        eor     r1, r0, r3
        and     r1, r1, #255
        ldr     r1, [r8, r1, lsl #2]
        eor     r3, r1, r3, lsr #8
        bl      send
        subs    r5, r5, #1
        bne     next_byte
.ifdef LCD_READER
        add     r6, r6, #1
        bl      display
.endif
        mvn     r12, r3
        bl      send32
        cmp     r4, r9
        blo     block
stop:
        strb    r10, [r7, #(0x73-0x19)]
        b       .
.ifdef LCD_READER
        @ Host holds FCLK high after the upload and after each 4096
        @ bytes. Use the C3OP busy/ready line while refreshing the LCD.
display:
        stmdb   sp!, {r3,lr}
        mov     r0, #0x80
        strb    r0, [r7]
        mov     r0, r6
        mov     r1, #0
        bl      lcd_show
        mov     r0, #0
        strb    r0, [r7]
        ldmia   sp!, {r3,pc}
.endif
        .include "pup_tx.inc"
.org 0x200
.ifdef LCD_READER
        .space 1024              @ CRC table patched by pack
.endif
