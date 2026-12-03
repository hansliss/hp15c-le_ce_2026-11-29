ENTRY(_start)
PROVIDE(feasibility_reserve = 0);
MEMORY
{
    flash (rx) : ORIGIN = 0x00004000, LENGTH = 112K - 17
    core (rw) : ORIGIN = 0x20006800, LENGTH = 6K
    retained (rw) : ORIGIN = 0x20000000, LENGTH = 26K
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
    ASSERT(SIZEOF(.text) + feasibility_reserve <= LENGTH(flash),
           "Feasibility image plus reserve exceeds CE application flash")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.llvm_addrsig) }
}
