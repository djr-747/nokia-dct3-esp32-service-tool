; COBBA identity reader for the DCT3 resident HPI path.
;
; Assemble with EARLY=1 for early MAD2, EARLY=0 for later devices.
;   tic54x-as --defsym EARLY=0 -o cobba_identity.obj firmware/handset/cobba_identity.asm
;   tic54x-objcopy -O binary cobba_identity.obj cobba_identity.bin
; The binary is little-endian 16-bit words. resident.c embeds the words
; starting at DSP address 0x0C00 and writes a two-word branch at the DSP
; reset entry 0x0F00 (`B 0x0C00`).
;
; Working sequence verified on a physical 8210:
;   - port 0 = (port 0 | 0x0D) & ~0x1E0, then port 0x0C = 0x10, matching the
;     observed on the later MAD2 interface;
;   - use the COBBA multi-transfer handshake (reg13 & 3 == 0 before an access,
;     reg13 & 0x0C == 0x0C after the first read) with bounded polls;
;   - read the boot-loader chip ID from reg15;
;   - run the full firmware COBBA init (regs 11, 13, 14, 3, 0);
;   - preserve reg0, set bit2 for the identity bank, read regs 5 and 6, then
;     restore reg0.
;
; Results at DSP data 0x0FE0..0x0FED (visible through the HPI window):
;   0x0FE0 0xC0BB magic
;   0x0FE1 0xA55A magic
;   0x0FE2 reg5 identity word
;   0x0FE3 reg6 identity word
;   0x0FE4 1 = completed
;   0x0FE6 port0 value
;   0x0FE7 status: 4=busy timeout, 8=write handshake timeout, 16=read handshake timeout
;   0x0FE9 1 = multi-transfer mode
;   0x0FEA reg15 chip ID
;   0x0FEB reg0 after setting bit2
;   0x0FEC reg3 init readback
;   0x0FED reg0 before setting bit2
; Internal cells: 0x0FF0 status, 0x0FF1 multi, 0x0FF2 saved B, 0x0FF3 saved A.

        .mmregs
        .text
        .org    0x0C00

MAGIC0  .set    0x0FE0
MAGIC1  .set    0x0FE1
RES5    .set    0x0FE2
RES6    .set    0x0FE3
DONE    .set    0x0FE4
ORIG0   .set    0x0FE5
PORT0   .set    0x0FE6
STATUS_R .set   0x0FE7
REG13_R .set    0x0FE8
MULTI_R .set    0x0FE9
REG15_R .set    0x0FEA
REG0_R  .set    0x0FED

STATUS  .set    0x0FF0
MULTI   .set    0x0FF1
SAVEB   .set    0x0FF2
SAVEA   .set    0x0FF3

start:
        STM     #0x1F00, SP
        STM     #0xFFA8, PMST
        SSBX    ST1, INTM
        ST      #(1-EARLY), *(MULTI)   ; early MAD2 uses single transfers

        PORTR   0, *(0x8)
        OR      #0x0D, A
        AND     #0xFE1F, A
        NOP
        PORTW   *(0x8), 0
        STL     A, *(PORT0)
        RPT     #22
        NOP

        LD      #(16+16*EARLY), A      ; release COBBA on DSPGenOut4 or DSPGenOut5
        STL     A, *(0x8)
        NOP
        PORTW   *(0x8), 0x0C

        ; Identify COBBA through register 15 using the selected transfer mode.
        LD      #15, B
        CALL    readreg
        STL     A, *(REG15_R)

        ; Full firmware COBBA init sequence.
        LD      #0x02A8, A
        LD      #11, B
        CALL    writereg
        LD      #0, A
        LD      #13, B
        CALL    writereg
        LD      #0, A
        LD      #14, B
        CALL    writereg
        LD      #0x0200, A
        LD      #3, B
        CALL    writereg
        LD      #0, A
        LD      #0, B
        CALL    writereg

        ; Verify reg3 init and read reg0 before/after setting bit2.
        LD      #3, B
        CALL    readreg
        STL     A, *(0x0FEC)
        LD      #0, B
        CALL    readreg
        STL     A, *(REG0_R)
        OR      #4, A
        LD      #0, B
        CALL    writereg
        LD      #0, B
        CALL    readreg
        STL     A, *(0x0FEB)

        LD      #5, B
        CALL    readreg
        STL     A, *(RES5)
        LD      #6, B
        CALL    readreg
        STL     A, *(RES6)

        LD      *(REG0_R), A
        AND     #0xFFFB, A
        LD      #0, B
        CALL    writereg

        LD      *(STATUS), A
        STL     A, *(STATUS_R)
        LD      *(MULTI), A
        STL     A, *(MULTI_R)
        ST      #0xC0BB, *(MAGIC0)
        ST      #0xA55A, *(MAGIC1)
        ST      #1, *(DONE)
done:
        B       done

wait_not_busy:
        STM     #0x1000, AR0
wnb_loop:
        PORTR   0x2D, *(0x9)
        AND     #0x1000, 16, A
        BC      wnb_ok, AEQ
        BANZ    wnb_loop, *AR0-
        LD      #0, A
        RET
wnb_ok:
        LD      #1, A
        RET

read_primitive:
        CALL    wait_not_busy
        BC      rp_busy, AEQ
        OR      #0x10, B
        NOP
        PORTW   *(0xB), 0x2C
        RPT     #14
        NOP
        CALL    wait_not_busy
        BC      rp_busy, AEQ
        PORTR   0x2D, *(0x8)
        RET
rp_busy:
        ORM     #0x0004, *(STATUS)
        LD      #0xFFFF, A
        RET

read_reg13:
        STL     B, *(SAVEB)
        LD      #13, B
        CALL    read_primitive
        LD      *(SAVEB), B
        AND     #0x0FFF, A
        RET

wait_status_ready:
        STM     #0x1000, AR1
wsr_loop:
        CALL    read_reg13
        AND     #0x0003, A
        BC      wsr_ok, AEQ
        BANZ    wsr_loop, *AR1-
        LD      #0, A
        RET
wsr_ok:
        LD      #1, A
        RET

wait_status_done:
        STM     #0x1000, AR1
wsd_loop:
        CALL    read_reg13
        AND     #0x000C, A
        SUB     #0x000C, A
        BC      wsd_ok, AEQ
        BANZ    wsd_loop, *AR1-
        LD      #0, A
        RET
wsd_ok:
        LD      #1, A
        RET

writereg:
        STL     A, *(SAVEA)
        STL     B, *(SAVEB)
        LD      *(MULTI), A
        BC      wr_single, AEQ
        CALL    wait_status_ready
        BC      wr_fail, AEQ
wr_single:
        CALL    wait_not_busy
        BC      wr_fail, AEQ
        LD      *(SAVEA), A
        LD      *(SAVEB), B
        PORTW   *(0x8), 0x2D
        AND     #0xFFEF, B
        NOP
        PORTW   *(0xB), 0x2C
        LD      #1, A
        RET
wr_fail:
        ORM     #0x0008, *(STATUS)
        LD      #0, A
        RET

readreg:
        STL     B, *(SAVEB)
        LD      *(MULTI), A
        BC      rr_single, AEQ
        CALL    wait_status_ready
        BC      rr_fail, AEQ
        LD      *(SAVEB), B
        CALL    read_primitive
        CALL    wait_status_done
        BC      rr_fail, AEQ
        LD      *(SAVEB), B
        CALL    read_primitive
        AND     #0x0FFF, A
        RET
rr_single:
        LD      *(SAVEB), B
        CALL    read_primitive
        AND     #0x0FFF, A
        RET
rr_fail:
        ORM     #0x0010, *(STATUS)
        LD      #0xFFFF, A
        RET
