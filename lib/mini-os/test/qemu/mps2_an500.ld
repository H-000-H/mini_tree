/* MPS2 AN385 (Cortex-M3) linker script for the mini-os kernel tests.
 * Code SRAM 0x00000000 (4M), data SRAM 0x20000000 (4M). */

ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 4M
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 4M
}

_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector : { KEEP(*(.isr_vector)) } > FLASH

    /* kernel brings itself up from constructors (heap, idle thread): keep them */
    .init_array : {
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
        . = ALIGN(4);
    } > FLASH

    .text : {
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
        _etext = .;
    } > FLASH

    _sidata = LOADADDR(.data);

    .data : {
        . = ALIGN(4);
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    .bss : {
        . = ALIGN(4);
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    /* kernel heap: between bss and the main stack */
    __mini_os_heap_start = ALIGN(8);
    __mini_os_heap_end   = __mini_os_heap_start + 0x80000; /* 512 KB, same as the F103 bench */

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) }
}
