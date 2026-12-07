/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

/* Vector table and reset handler for MPS2 and micro:bit firmware (Armv6-M / Armv7-M). C,
 * because the reset handler calls main(), which C++ forbids. The linker script provides the
 * __data_*__, __bss_*__ and __stack_bottom__/__stack_top__ symbols. */

#include <stdint.h>
#include <string.h>

extern uint32_t __data_load__;
extern uint32_t __data_start__;
extern uint32_t __data_end__;
extern uint32_t __bss_start__;
extern uint32_t __bss_end__;
extern uint32_t __stack_bottom__;
extern uint32_t __stack_top__;

int main(void);
void __libc_init_array(void);
void chronos_board_init(void);
void chronos_board_exit(int status) __attribute__((noreturn));
void chronos_board_fault(void) __attribute__((noreturn));

void Reset_Handler(void);
void Default_Handler(void);

/* Weak handlers: firmware overrides them by defining the same symbol with C linkage. */
void NMI_Handler(void) __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void MemManage_Handler(void) __attribute__((weak, alias("Default_Handler")));
void BusFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void UsageFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SVC_Handler(void) __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void) __attribute__((weak, alias("Default_Handler")));
void UART0RX_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void UART0TX_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIMER0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIMER1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DUALTIMER_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));

typedef void (*handler)(void);

__attribute__((section(".vectors"), used)) const handler g_vectors[16 + 32] = {
    (handler)&__stack_top__,
    Reset_Handler,
    NMI_Handler,
    HardFault_Handler,
    MemManage_Handler,
    BusFault_Handler,
    UsageFault_Handler,
    0,
    0,
    0,
    0,
    SVC_Handler,
    0,
    0,
    PendSV_Handler,
    SysTick_Handler,
    /* External interrupts (AN385 numbering). */
    UART0RX_IRQHandler,   /* 0 */
    UART0TX_IRQHandler,   /* 1 */
    Default_Handler,      /* 2 */
    Default_Handler,      /* 3 */
    Default_Handler,      /* 4 */
    Default_Handler,      /* 5 */
    Default_Handler,      /* 6 */
    Default_Handler,      /* 7 */
    TIMER0_IRQHandler,    /* 8 */
    TIMER1_IRQHandler,    /* 9 */
    DUALTIMER_IRQHandler, /* 10 */
};

void Default_Handler(void)
{
    chronos_board_fault();
}

/* Stack paint pattern; firmware measures the high-water mark by scanning for it. */
#define CHRONOS_STACK_PAINT 0xC5C5C5C5U

void Reset_Handler(void)
{
    /* Paint the stack below this frame, keeping 64 bytes clear of it (nothing deeper has been
     * pushed yet). */
    uintptr_t sp = 0;
    __asm volatile("mov %0, sp" : "=r"(sp));
    const uintptr_t limit = sp - 64U;
    for (uintptr_t a = (uintptr_t)&__stack_bottom__; a < limit; a += 4U)
    {
        *(volatile uint32_t*)a = CHRONOS_STACK_PAINT;
    }
    memcpy(&__data_start__, &__data_load__, (size_t)((uintptr_t)&__data_end__ - (uintptr_t)&__data_start__));
    memset(&__bss_start__, 0, (size_t)((uintptr_t)&__bss_end__ - (uintptr_t)&__bss_start__));
#if defined(__ARM_FP)
    /* CPACR: full access to CP10/CP11 before any floating-point instruction. */
    *(volatile uint32_t*)0xE000ED88U |= (0xFU << 20U);
    __asm volatile("dsb\n\tisb" ::: "memory");
#endif
    __libc_init_array();
    chronos_board_init();
    chronos_board_exit(main());
}

/* -nostartfiles drops crti/crtn; newlib's __libc_init_array still calls _init. */
void _init(void)
{
}

void _fini(void)
{
}
