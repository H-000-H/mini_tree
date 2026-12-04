/* STM32H743 (Renode stm32h743.repl): 1 MB flash at 0x08000000,
 * 512 KB AXI SRAM at 0x24000000 (DTCM at 0x20000000 is left alone). */

ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 1024K
    RAM   (rwx) : ORIGIN = 0x24000000, LENGTH = 512K
}

_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector : {
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > FLASH

    /* the kernel brings itself up from constructors, so they must survive */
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
        . = ALIGN(8);
        _ebss = .;
    } > RAM

    /* mini-log fault dump buffer (debug-screen-err-log-cortex-m.S).
     * Must be reserved before the heap arenas below, otherwise the heap would
     * overwrite the register snapshot. */
    .severe_hault_log (NOLOAD) : {
        . = ALIGN(8);
        *(.severe_hault_log)
        . = ALIGN(8);
    } > RAM

    /* two disjoint arenas: the kernel heap (mini-os backend) and the C library
     * heap (bare backend). Sharing them corrupts one with the other. */
    . = ALIGN(8);
    __mini_os_heap_start = .;
    __mini_os_heap_end   = __mini_os_heap_start + 192K;

    __test_heap_start = __mini_os_heap_end;
    __test_heap_end   = _estack - 0x1000;

    /DISCARD/ : {
        *(.ARM.exidx*)
        *(.ARM.extab*)
    }
}
