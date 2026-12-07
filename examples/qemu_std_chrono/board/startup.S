/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

/* Cortex-M reset: paint the whole stack (for the high-water measurement), enable the FPU when
 * built for one, copy .data, zero .bss, run C++ static constructors, board_init(), main(). */

    .syntax unified
    .thumb

    .section .vectors, "a"
    .align 2
    .global vector_table
vector_table:
    .word __stack_top
    .word reset_handler
    .word fault_handler     /* NMI */
    .word fault_handler     /* HardFault */
    .word fault_handler     /* MemManage */
    .word fault_handler     /* BusFault */
    .word fault_handler     /* UsageFault */
    .word 0, 0, 0, 0
    .word fault_handler     /* SVCall */
    .word fault_handler     /* DebugMonitor */
    .word 0
    .word fault_handler     /* PendSV */
    .word systick_handler
    /* External interrupts 0..31 (MPS2: 8 = TIMER0, 9 = TIMER1). */
    .word unused_irq, unused_irq, unused_irq, unused_irq
    .word unused_irq, unused_irq, unused_irq, unused_irq
    .word timer0_irq_handler, timer1_irq_handler, unused_irq, unused_irq
    .word unused_irq, unused_irq, unused_irq, unused_irq
    .word unused_irq, unused_irq, unused_irq, unused_irq
    .word unused_irq, unused_irq, unused_irq, unused_irq
    .word unused_irq, unused_irq, unused_irq, unused_irq
    .word unused_irq, unused_irq, unused_irq, unused_irq

    .text
    .thumb_func
    .global reset_handler
reset_handler:
    /* Paint [__stack_bottom, __stack_top): nothing has been pushed yet. */
    ldr r0, =__stack_bottom
    ldr r1, =__stack_top
    ldr r2, =0xC5C5C5C5
1:  cmp r0, r1
    bhs 2f
    str r2, [r0], #4
    b 1b
2:
#if defined(__ARM_FP)
    /* CPACR: full access to CP10/CP11 before any floating-point instruction. */
    ldr r0, =0xE000ED88
    ldr r1, [r0]
    orr r1, r1, #(0xF << 20)
    str r1, [r0]
    dsb
    isb
#endif
    ldr r0, =__data_start
    ldr r1, =__data_end
    ldr r2, =__data_load
3:  cmp r0, r1
    bhs 4f
    ldr r3, [r2], #4
    str r3, [r0], #4
    b 3b
4:  ldr r0, =__bss_start
    ldr r1, =__bss_end
    movs r2, #0
5:  cmp r0, r1
    bhs 6f
    str r2, [r0], #4
    b 5b
6:  ldr r4, =__init_array_start
    ldr r5, =__init_array_end
7:  cmp r4, r5
    bhs 8f
    ldr r3, [r4], #4
    blx r3
    b 7b
8:  bl board_init
    bl main
    bl board_exit
9:  wfi
    b 9b

    .thumb_func
    .weak unused_irq
unused_irq:
    b fault_handler

    .pool
