/* Emulator-only NSM-3 control image. No OS. Optional AccIF worker.
 * Run as a raw, explicit 8210 profile. Never send this to a phone.
 * Observe mailbox, received queue pointers and interrupt latch in ARM RAM.
 */
.syntax unified
.cpu arm7tdmi
.arm
.text
.word 0x20650f59, 0x05fd8012
.org 0x40,0xff
entry:
        mov r0,#0x20000
        mov r1,#0x10000
        mov r2,#0x100000
        mov r3,#0
        strb r3,[r0,#2]
        mov r4,#0x1000
clear:  subs r4,r4,#4
        str r3,[r1,r4]
        bne clear
        mvn r3,#0
        strh r3,[r1,#4]        @ 8210 boot status sentinel
.ifdef LOAD_ACCIF
        adr r6,program
        add r7,r6,#(program_end-program)
        add r8,r1,#0xe00
copy:   ldrh r3,[r6],#2
        strh r3,[r8],#2
        cmp r6,r7
        blo copy
        add r9,r1,#0x700       @ DSP 0xb80
.ifdef TEST_UPLOAD
        mov r5,#132
.else
        mov r5,#7
.endif
        strh r5,[r9,#-28]      @ DSP 0xb72, RX word count minus one
.endif
        ldr r3,[r1,#0xe00]     @ C54x address 0xf00
        str r3,[r2,#4]
        mov r3,#1
        strb r3,[r0,#2]        @ NSM-3 DSP release
        strb r3,[r2]
        add r4,r1,#0x100
loop:   ldrh r5,[r1,#4]
        strh r5,[r2,#8]
        ldrh r5,[r1,#0xe4]
        strh r5,[r2,#10]
        ldrh r5,[r4,#0xc8]
        strh r5,[r2,#12]
        ldrh r5,[r4,#0xca]
        strh r5,[r2,#14]
        ldrb r5,[r0,#8]
        strb r5,[r2,#16]
        ldrb r5,[r0,#9]
        and r5,r5,#0x10
        strb r5,[r2,#17]
.ifdef LOAD_ACCIF
        ldrh r5,[r9,#-32]
        strh r5,[r2,#18]
        tst r5,#0x8000
        beq loop
        ldrb r5,[r0,#9]
        tst r5,#0x10           @ require HINT (IRQ4) as well as a mailbox
        beq loop
        mov r5,#0x10
        strb r5,[r0,#9]
        mov r10,#0
        mov r12,#0
.ifdef TEST_UPLOAD
        ldr r7,=266
.else
        mov r7,#16
.endif
read:   ldrh r5,[r9,r10]
        eor r12,r12,r5
        add r11,r2,#32
        strh r5,[r11,r10]
        add r10,r10,#2
        cmp r10,r7
        blo read
        cmp r12,#0             @ Check both interleaved XOR bytes
        bne reject
        ldrh r5,[r9]
        cmp r5,#0x1e00
        bne reject
        ldrh r5,[r9,#2]
.ifdef TEST_UPLOAD
        ldr r6,=0x0cfc
        cmp r5,r6
        bne reject
        ldrh r5,[r9,#4]
        ldr r6,=258
        cmp r5,r6
        bne reject
        ldrh r5,[r9,#6]
        ldr r6,[r2,#20]
        cmp r5,r6
        bne reject
        cmp r5,#16
        bhs reject
        add r7,r2,#0x1000
        add r7,r7,r5,lsl #8
        add r8,r2,#40         @ save actual received payload in ARM SRAM
        mov r11,#128
store:  ldrh r6,[r8],#2
        strh r6,[r7],#2
        subs r11,r11,#1
        bne store
        sub r7,r7,#256
        ldr r8,=0x204000      @ compare SRAM against the independent page
        add r8,r8,r5,lsl #8
        mov r11,#128
check:  ldrh r6,[r8],#2
        ldrh r10,[r7],#2
        cmp r6,r10
        bne reject
        subs r11,r11,#1
        bne check
        orr r5,r5,#0xfc00
.else
        ldr r6,=0x0cfe
        cmp r5,r6
        beq chunk
        ldr r6,=0x0cd1
        cmp r5,r6
        bne reject
        ldrh r5,[r9,#12]
        mov r5,r5,lsr #8
        and r5,r5,#7
        orr r5,r5,#0xd100      @ D1 and 3-bit sequence
.endif
        ldr r6,=0x1e0c
        strh r6,[r9,#32]
        mov r7,#0x7f
        strh r7,[r9,#34]
        mov r8,#2
        strh r8,[r9,#36]
        strh r5,[r9,#38]
        eor r6,r6,r7
        eor r6,r6,r8
        eor r6,r6,r5
        strh r6,[r9,#40]
        mov r3,#4             @ 5 words, DSP uses BANZ
accept: ldr r5,[r2,#20]
        add r5,r5,#1
        str r5,[r2,#20]
        strh r3,[r9,#-32]
        b loop
.ifndef TEST_UPLOAD
chunk:  ldrh r5,[r9,#4]       @ fixture protocol FE -> FD, fixed 256 B
        cmp r5,#8
        bne reject
        ldrh r5,[r9,#6]
        cmp r5,#16            @ only the 16 chunks of our test page
        bhs reject
        ldr r6,=0x1e0c
        strh r6,[r9,#32]
        mov r7,#0xfd
        strh r7,[r9,#34]
        ldr r8,=0x102
        strh r8,[r9,#36]
        strh r5,[r9,#38]
        eor r6,r6,r7
        eor r6,r6,r8
        eor r6,r6,r5
        ldr r7,=0x204000
        add r7,r7,r5,lsl #8
        add r8,r9,#40
        mov r11,#128
payload:
        ldrh r5,[r7],#2
        strh r5,[r8],#2
        eor r6,r6,r5
        subs r11,r11,#1
        bne payload
        strh r6,[r8]
        mov r3,#132           @ 133 words
        b accept
.endif
reject: ldr r5,[r2,#24]
        add r5,r5,#1
        str r5,[r2,#24]
        mov r5,#0
        strh r5,[r9,#-32]
.endif
        b loop
        .ltorg
.ifdef LOAD_ACCIF
program:
        .incbin "accif.be16"
program_end:
.endif
.ifdef TEST_PAGE
        .org 0x4000,0xff
        .incbin "fixture.bin"
.endif
.org 0x1fffff,0xff
.byte 0xff
