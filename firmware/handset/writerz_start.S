/* Emulator-only compressed writer. D3FP recognizes the C3OP header at offset
 * 4 and C3B1 at payload offset 0x1000. Parameters at 0x10/0x14 are patched
 * by the host before loading. The C entry verifies and decompresses the
 * framed batch into high SRAM, then invokes the normal C3 writer. */
.syntax unified
.cpu arm7tdmi
.arm
.section .start,"ax"
.global entry
.word entry
.ascii "C3OP"
.org 0x10
.global xfer_busc
xfer_busc: .word 0
.global xfer_cfg
xfer_cfg: .word 0
.org 0x20
entry:
        mov     sp, #0xf000
        mov     r7, #0x20000
        add     r7, r7, #0x19
        mov     r0, #0x80
        strb    r0, [r7]
        mov     r0, #0x10
        ldr     r0, [r0]
        mov     r1, #0x14
        ldr     r1, [r1]
        bl      xfer_arm
        mov     r6, #0xe000
        mov     r4, #6
        mov     r0, #0
        strb    r0, [r7]
1:      ldr     r12, [r6], #4
        bl      send32
        subs    r4, r4, #1
        bne     1b
        b       .
        .include "pup_tx.inc"
