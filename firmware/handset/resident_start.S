/* RS01. BT2 enters the service once, before the first command. */
.syntax unified
.cpu arm7tdmi
.arm
.section .start,"ax"
.global entry
.word entry
.global board_option
board_option: .word 0    @ fixed board setup selected by the ESP, never host data
.word 0
.ascii "RS01"
.global lcd_info
lcd_info: .word 0
.global lcd_state
lcd_state: .word 0
.org 0x20
entry:
        msr     cpsr_c, #0xd3      @ mask IRQ/FIQ; PUP timing is polled, not interrupt-driven
#ifdef DCT3_API
        ldr     sp, =0x10300       @ reclaim BT2 space after the jump
#else
        mov     sp, #0xf000
#endif
        bl      service
        b       .         @ never execute installed firmware on exit

@ The PUP hardware receives bytes on FCLK. Reading DATA clears RX-ready.
@ A silent cable leaves the CPU here with both watchdogs still armed.
.global receive_buffer
.type receive_buffer,%function
receive_buffer:
        mov     r2, #0x20000
#ifdef DCT3_API
        @ Byte stores to API RAM duplicate the byte on both lanes. All
        @ receive requests in this build are whole big-endian words.
        mov     r12, #0
#endif
1:      ldrb    r3, [r2, #0x19]
        tst     r3, #0x20
        beq     1b
        ldrb    r3, [r2, #0x1a]
#ifdef DCT3_API
        orr     r12, r3, r12, lsl #8
        @ The last byte of each word arrives with 1 modulo 4 left.
        and     r3, r1, #3
        cmp     r3, #1
        streq   r12, [r0], #4
#else
        strb    r3, [r0], #1
#endif
        subs    r1, r1, #1
        bne     1b
        bx      lr

@ Preserve the C ABI. Each transmitted byte drains its PUP receive byte.
.global send_buffer
.type send_buffer,%function
send_buffer:
        stmdb   sp!, {r4,r5,r7,lr}
        mov     r4, r0
        mov     r5, r1
        mov     r7, #0x20000
        add     r7, r7, #0x19
1:      ldrb    r0, [r4], #1
        @ Prepare each bit ahead of the falling edge. Keep the low-to-TX
        @ path to one store and remove the per-bit loop branch.
        .set bit,7
        .rept 8
        mov     r2, r0, lsl #bit
        and     r2, r2, #0x80     @ never drive the other PUP control bits
2:      ldrb    r1, [r7]
        tst     r1, #0x40
        bne     2b
        strb    r2, [r7]
3:      ldrb    r1, [r7]
        tst     r1, #0x40
        beq     3b
        .set bit,bit-1
        .endr
        @ Allow PUP's completed receive byte to reach DATA before the
        @ turnaround. The original loop took two instructions here.
        nop
        nop
        nop
        nop
        ldrb    r1, [r7, #1]
        subs    r5, r5, #1
        bne     1b
        ldmia   sp!, {r4,r5,r7,lr}
        bx      lr
