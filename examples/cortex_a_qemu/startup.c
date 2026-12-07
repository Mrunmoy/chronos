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

int main(void);
void __libc_init_array(void);

/* newlib's __libc_init_array references these; provide empty crti stubs. */
void _init(void)
{
}
void _fini(void)
{
}

__attribute__((naked, noreturn, section(".text.boot"))) void _start(void)
{
    __asm volatile(
        "ldr sp, =__stack_top__\n\t"
        "b chronos_a9_reset\n\t");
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
