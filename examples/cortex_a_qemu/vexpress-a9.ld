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
        . = ALIGN(8);
    } > RAM

    .ARM.exidx : {
        *(.ARM.exidx*)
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
    . = . + 16K;
    __stack_top__ = .;
}
