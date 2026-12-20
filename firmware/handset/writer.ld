ENTRY(entry)
SECTIONS
{
    . = 0;
    .image : { KEEP(*(.start)) *(.text*) *(.glue_7*) *(.rodata*) . = ALIGN(4); }
    ASSERT(SIZEOF(.image) <= 0x1000, "Writer overlaps request")
    .state : { *(.data*) *(.bss*) *(COMMON) }
    ASSERT(SIZEOF(.state) == 0, "No writable globals in RAM code")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
