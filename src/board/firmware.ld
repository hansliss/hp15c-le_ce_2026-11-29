ENTRY(_start)
PROVIDE(feasibility_reserve = 0);
MEMORY
{
    flash (rx) : ORIGIN = 0x00100000, LENGTH = 128K
    core (rw) : ORIGIN = 0x00200000, LENGTH = 4K
    retained (rw) : ORIGIN = 0x00300000, LENGTH = 2K
}
SECTIONS
{
    .text : {
        KEEP(*(.text.start))
        *(.text .text.*)
        *(.rodata .rodata.*)
    } > flash
    .retained (NOLOAD) : { *(.retained) } > retained
    .board_work (NOLOAD) : { *(.board_work) } > core
    ASSERT(SIZEOF(.board_work) <= 8, "Unexpected board work state")
    .data : { *(.data*) }
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
    ASSERT(!SIZEOF(.data) && !SIZEOF(.bss), "Unexpected writable state outside retained SRAM")
    ASSERT(SIZEOF(.text) + feasibility_reserve <= LENGTH(flash) - 2,
           "Feasibility image plus reserve exceeds 128 KiB")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.llvm_addrsig) }
}
