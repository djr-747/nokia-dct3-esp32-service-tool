/* BT2 and its stack occupy the first 768 and last 64 bytes during
 * upload. The reader reclaims the first 768 bytes for stack and I2C. */
ENTRY(entry)
SECTIONS
{
    . = 0x10300;
    .image : {
        KEEP(*(.start))
        *(.text*) *(.glue_7*) *(.rodata*)
        . = ALIGN(4);
    }
    ASSERT(SIZEOF(.image) <= 0xcc0, "Reader overlaps the BT2 stack")
    .state : { *(.data*) *(.bss*) *(COMMON) }
    ASSERT(SIZEOF(.state) == 0, "No implicit writable state in reader")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
