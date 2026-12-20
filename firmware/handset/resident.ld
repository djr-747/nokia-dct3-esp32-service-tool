ENTRY(entry)
SECTIONS
{
    . = 0;
    .image : { KEEP(*(.start)) *(.text*) *(.glue_7*) *(.rodata*) . = ALIGN(4); }
    ASSERT(SIZEOF(.image) <= 0x2000, "Resident overlaps request buffer")
    .state : { *(.data*) *(.bss*) *(COMMON) }
    ASSERT(SIZEOF(.state) == 0, "No implicit writable state in resident")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
