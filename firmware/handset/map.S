/* NSM-3. Alternate only 0x20073 bit 2 and compare addresses that differ
 * by CPU A20. Restore the initial byte. Read the x16 CFI geometry table
 * and return to array mode. No erase, programming or lock changes. */
.syntax unified
.cpu arm7tdmi
.arm
.section .text
.global entry
.word entry
.word 0, 0
magic: .ascii "MAP1"
.org 0x20
entry:
        mov     r4, #0x40000
        mov     r5, #0x20000
        mov     r6, #0x1000
        add     r7, r5, #0x19
        ldrb    r8, [r5, #0x73]
        bic     r9, r8, #4
        orr     r10, r8, #4
        bl      snapshot
        .rept   2
        strb    r9, [r5, #0x73]
        bl      snapshot
        strb    r10, [r5, #0x73]
        bl      snapshot
        .endr
        strb    r8, [r5, #0x73]
        bl      snapshot

        mov     r0, #0x200000
        mov     r1, #0x98
        strh    r1, [r0, #0xaa]
        mov     r2, #0x20
1:      ldrh    r1, [r0, r2]
        strb    r1, [r6], #1
        add     r2, r2, #2
        cmp     r2, #0x70
        blo     1b
        mov     r1, #0xff
        strh    r1, [r0]
        ldr     r12, magic
        bl      send32
        mov     r4, #0x1000
        mov     r8, #0x200
        mvn     r3, #0
2:      ldrb    r0, [r4], #1
        eor     r1, r0, r3
        and     r1, r1, #255
        ldr     r1, [r8, r1, lsl #2]
        eor     r3, r1, r3, lsr #8
        bl      send
        cmp     r4, r6
        blo     2b
        mvn     r12, r3
        bl      send32
stop:   b       stop

snapshot:
        ldr     r0, [r4]
        str     r0, [r6], #4
        .irp    offset,0x72,0x73,0xb3,0x33
        ldrb    r0, [r5, #\offset]
        strb    r0, [r6], #1
        .endr
        mov     r0, #0x200000
        mov     r1, #0x100000
        .rept  2
        ldr     r2, [r0]
        ldr     r3, [r0, r1]
        stmia   r6!, {r2,r3}
        add     r0, r0, #0xf0000
        .endr
        mov     r0, #0x300000
        sub     r0, r0, #4
        ldr     r2, [r0]
        ldr     r3, [r0, r1]
        stmia   r6!, {r2,r3}
        bx      lr
        .include "pup_tx.inc"
.org 0x200
