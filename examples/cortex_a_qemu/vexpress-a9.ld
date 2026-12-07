/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */
/* Versatile Express A9: QEMU -kernel loads the image at the start of DRAM (0x60000000). */

ENTRY(_start)

MEMORY
{
    RAM (rwx) : ORIGIN = 0x60000000, LENGTH = 128M
}

SECTIONS
{
    .text : {
        KEEP(*(.text.boot))
        *(.text*)
        *(.rodata*)
        KEEP(*(.init))
        KEEP(*(.fini))
        . = ALIGN(8);
    } > RAM

    .ARM.exidx : {
        *(.ARM.exidx*)
    } > RAM

    /* C++ dynamic initialisers (newlib __libc_init_array). */
    .init_array : {
        . = ALIGN(4);
        __preinit_array_start = .;
        KEEP(*(.preinit_array))
        __preinit_array_end = .;
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
        __fini_array_start = .;
        KEEP(*(.fini_array))
        __fini_array_end = .;
    } > RAM

    .data : {
        __data_start__ = .;
        *(.data*)
        . = ALIGN(8);
        __data_end__ = .;
    } > RAM

    __data_load__ = LOADADDR(.data);

    .bss (NOLOAD) : {
        __bss_start__ = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end__ = .;
    } > RAM

    . = ALIGN(16);
    __stack_bottom__ = .;
    . = . + 64K;
    __stack_top__ = .;

    . = ALIGN(16);
    __irq_stack_bottom__ = .;
    . = . + 4K;
    __irq_stack_top__ = .;
}
