/* Emulator-only compressed page reader. The D3FP reader recognizer requires
 * the "DR34" signature at code offset 12 and rejects short (<1536 byte)
 * images, so the build pads the final binary to 4096 bytes. Output uses a
 * "DRZ1" magic followed by two 4104-byte rows per page:
 *   addr, slot[0..4095], crc(slot), addr+4096, slot2[0..4095], crc(slot2)
 * The two slots hold one 28-byte framed, compressed (or raw) page block.
 */
.syntax unified
.cpu arm7tdmi
.arm
.section .start,"ax"
.global entry
.word entry
.global first
first: .word 0x200000
.global limit
limit: .word 0x201000
magic: .ascii "DR34"
.global xfer_busc
xfer_busc: .word 0
.global xfer_cfg
xfer_cfg: .word 0
.org 0x20
entry:
        mov     sp, #0xf000
        bl      readerz_main
        b       .
