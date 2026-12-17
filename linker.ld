ENTRY(_start)
SECTIONS
{
    . = 0x00100000;
    __kernel_start = .;
    ___kernel_start = .;
    .text : { *(.text*) }
    .data : { *(.data*) }
    .rdata : {
        __rdata_start = .;
        ___rdata_start = .;
        *(.rdata*)
        *(.rodata*)
        __rdata_end = .;
        ___rdata_end = .;
    }
    .bss : {
        __bss_start = .;
        ___bss_start = .;
        *(.bss*)
        *(COMMON)
        __bss_end = .;
        ___bss_end = .;
    }
    __kernel_end = .;
    ___kernel_end = .;
    /DISCARD/ : { *(.reloc*) *(.pdata*) *(.xdata*) *(.eh_frame*) *(.comment) }
}
