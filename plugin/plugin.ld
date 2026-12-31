/* A Luma plugin: one block of code and data at 0x07000100, just after the header Luma writes. */
OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(_start)
SECTIONS
{
    . = 0x07000100;
    .text : { KEEP(*(.start)) *(.text .text.* .glue_7 .glue_7t .stub .gnu.linkonce.t*) KEEP(*(.init)) KEEP(*(.fini)) . = ALIGN(8); }
    .rodata : { *(.rodata .rodata.* .gnu.linkonce.r*) . = ALIGN(4); __tdata_align = .; LONG(8); . = ALIGN(8); }
    .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) }
    __exidx_start = .; .ARM.exidx : { *(.ARM.exidx* .gnu.linkonce.armexidx.*) } __exidx_end = .;
    .data : ALIGN(8) { *(.data .data.* .gnu.linkonce.d*) . = ALIGN(8); }
    .tdata : ALIGN(8) { __tdata_lma = .; *(.tdata .tdata.* .gnu.linkonce.td.*) . = ALIGN(4); __tdata_lma_end = .; }
    .tbss : ALIGN(8) { *(.tbss .tbss.* .gnu.linkonce.tb.* .tcommon) . = ALIGN(4); }
    .init_array : { __preinit_array_start = .; KEEP(*(.preinit_array)) __preinit_array_end = .; __init_array_start = .; KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array)) __init_array_end = .; }
    .fini_array : { __fini_array_start = .; KEEP(*(.fini_array)) KEEP(*(SORT(.fini_array.*))) __fini_array_end = .; . = ALIGN(8); }
    __file_end__ = .;
    .bss (NOLOAD) : ALIGN(8) { __bss_start__ = .; *(.dynbss .bss .bss.* .gnu.linkonce.b* COMMON) . = ALIGN(8) + 8; . = ALIGN(8); __tls_start = .; . += SIZEOF(.tdata) + 8 + SIZEOF(.tbss); __tls_end = .; . = ALIGN(8); __bss_end__ = .; }
    __end__ = .;
    /DISCARD/ : { *(.group .comment .note .note.*) }
}
