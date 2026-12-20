ENTRY(entry)
SECTIONS
{
    . = 0;
    .text : {
        KEEP(*(.start))
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    }
    ASSERT(SIZEOF(.text) <= 4096, "Compressed reader exceeds 4 KiB")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }
}
