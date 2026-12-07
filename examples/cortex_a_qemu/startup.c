/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */
/* Minimal Cortex-A9 reset in C so the top-level project need not enable ASM. */

#include <stdint.h>

extern uint32_t __data_load__;
extern uint32_t __data_start__;
extern uint32_t __data_end__;
extern uint32_t __bss_start__;
extern uint32_t __bss_end__;
extern uint32_t __stack_top__;
extern uint32_t __irq_stack_top__;

int main(void);
void __libc_init_array(void);
void chronos_a9_irq_c(void);

/* newlib's __libc_init_array references these; provide empty crti stubs. */
void _init(void)
{
}
void _fini(void)
{
}

/* Enable CP10/CP11 and FPEXC.EN so hard-float code does not undef-insn fault.
 * Arm Cortex-A9 TRM / Armv7-A ARM: CPACR bits [23:20], FPEXC bit 30. */
static void enable_vfp(void)
{
    uint32_t cpacr = 0;
    __asm volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(cpacr));
    cpacr |= (0xFu << 20);
    __asm volatile("mcr p15, 0, %0, c1, c0, 2" ::"r"(cpacr) : "memory");
    __asm volatile("isb" ::: "memory");
    uint32_t fpexc = 0;
    __asm volatile("vmrs %0, fpexc" : "=r"(fpexc));
    fpexc |= (1u << 30);
    __asm volatile("vmsr fpexc, %0" ::"r"(fpexc) : "memory");
}

/* Point VBAR at our vector table (Cortex-A9; Armv7-A B1.8). */
static void install_vectors(void)
{
    extern void chronos_a9_vectors(void);
    __asm volatile("mcr p15, 0, %0, c12, c0, 0" ::"r"((uintptr_t)chronos_a9_vectors)
                   : "memory");
    __asm volatile("isb" ::: "memory");
}

__attribute__((naked, noreturn, section(".text.boot"))) void _start(void)
{
    __asm volatile(
        "ldr sp, =__stack_top__\n\t"
        "b chronos_a9_reset\n\t");
}

/* IRQ entry: switch to IRQ stack, save caller regs, call C, restore, return from exception. */
__attribute__((naked, section(".text.vectors"))) void chronos_a9_irq(void)
{
    __asm volatile(
        "ldr sp, =__irq_stack_top__\n\t"
        "sub lr, lr, #4\n\t"
        "push {r0-r3, r12, lr}\n\t"
        "bl chronos_a9_irq_c\n\t"
        "pop {r0-r3, r12, lr}\n\t"
        "movs pc, lr\n\t");
}

/* Eight ARM exception entries; unused ones loop. Aligned for VBAR. */
__attribute__((naked, aligned(32), section(".text.vectors"))) void chronos_a9_vectors(void)
{
    __asm volatile(
        "b _start\n\t"           /* Reset */
        "b .\n\t"                /* Undefined */
        "b .\n\t"                /* SVC */
        "b .\n\t"                /* Prefetch abort */
        "b .\n\t"                /* Data abort */
        "nop\n\t"                /* Reserved */
        "b chronos_a9_irq\n\t"   /* IRQ */
        "b .\n\t"                /* FIQ */
    );
}

void chronos_a9_reset(void)
{
    uint32_t* src = &__data_load__;
    uint32_t* dst = &__data_start__;
    while (dst < &__data_end__)
    {
        *dst++ = *src++;
    }
    for (dst = &__bss_start__; dst < &__bss_end__;)
    {
        *dst++ = 0;
    }
    enable_vfp();
    install_vectors();
    __libc_init_array();
    const int status = main();
    /* Angel SYS_EXIT (0x18): reason in r1. */
    const uint32_t reason = (status == 0) ? 0x20026U : 0x20023U;
    register uint32_t r0 asm("r0") = 0x18U;
    register uint32_t r1 asm("r1") = reason;
    __asm volatile("svc 0x00123456" : "+r"(r0), "+r"(r1) : : "memory", "cc");
    for (;;)
    {
    }
}
