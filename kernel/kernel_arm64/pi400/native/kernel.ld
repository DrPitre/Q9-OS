ENTRY(_start)
SECTIONS
{
    . = 0x00200000;
    .module_header : { KEEP(*(.module_header)) }
    .text : { KEEP(*(.text.boot)) *(.text .text.*) }
    ASSERT(_start == 0x00200800, "fixed raw-boot entry moved")
    .rodata : ALIGN(16) { *(.rodata .rodata.*) }
    __data_load = ALIGN(., 16);
    /* Initialized mutable state runs after BSS. Its load image remains immutable. */
    .data 0x00400000 : AT(__data_load) {
        __data_start = .; *(.data .data.*) BYTE(0); . = ALIGN(16); __data_end = .;
    }
    .image_crc (__data_load + SIZEOF(.data)) : AT(__data_load + SIZEOF(.data)) {
        . = ALIGN(. + 4, 4096) - 4; __module_crc = .; LONG(0);
    }
    __image_end = .;
    .bss __image_end (NOLOAD) : AT(__image_end) {
        __bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(16);
    }
    ASSERT(ADDR(.bss) + SIZEOF(.bss) <= 0x00400000, "native BSS overlaps initialized state")
    __bss_end = __data_end;
    .stack __data_end (NOLOAD) : AT(__data_end) { . += 0x10000; __stack_top = .; }
    ASSERT(__stack_top < 0x01000000, "native kernel exceeds reserved low-memory region")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
