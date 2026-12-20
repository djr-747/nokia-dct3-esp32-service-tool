/* Offline-tested C3 algorithm. Excluded from the normal ESP32 build.
 * BT2 starts this image at 0x20. The request starts at 0x1000.
 * The result is six big-endian words at 0xe000.
 */
.syntax unified
.cpu arm7tdmi
.arm
.section .start,"ax"
.global entry
.word entry
.ascii "C3OP"
#ifdef DCT3_LCD
.org 0x10
.global lcd_info
lcd_info: .word 0
#endif
.org 0x20
entry:
        mov     sp, #0xf000
        mov     r7, #0x20000
        add     r7, r7, #0x19
        mov     r0, #0x80
        strb    r0, [r7]        @ busy while the host holds FCLK high
        mov     r0, #0x1000
        mov     r1, #0xe000
        bl      execute_job
        mov     r6, #0xe000
        mov     r4, #6
        mov     r0, #0
        strb    r0, [r7]        @ ready for synchronous read
1:      ldr     r12, [r6], #4
        bl      send32
        subs    r4, r4, #1
        bne     1b
        b       .
        .include "pup_tx.inc"
