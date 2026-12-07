// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// MPS2 glue for the picolibc build. picolibc's own crt0 and picolibc.ld do the C runtime
// start-up (data/bss/TLS, init arrays, exit); this file supplies what they leave to the board:
// a vector table with the board's interrupts (replacing picolibc's 16-entry weak default),
// the board/Chronos initialisation as the first constructor, and _exit().

#include "board/board.hpp"

#include <cstdint>

extern "C"
{
extern uint32_t __stack[];          // NOLINT(bugprone-reserved-identifier): picolibc.ld
extern uint32_t __stack_bottom__[]; // NOLINT(bugprone-reserved-identifier): --defsym
void _start();
// Board hooks and handlers (board/board.cpp, kit naming).
void chronos_board_init();
[[noreturn]] void chronos_board_exit(int code);
[[noreturn]] void chronos_board_fault();
void SysTick_Handler();
void TIMER0_IRQHandler();
void TIMER1_IRQHandler();
}

namespace
{

using handler = void (*)();

void fault_handler()
{
    chronos_board_fault();
}

void unused_irq()
{
    chronos_board_fault();
}

// Paint the part of the stack below the current frame, before any application code runs.
[[gnu::noinline]] void paint_stack()
{
    uint32_t marker = 0;
    auto* limit = &marker - 16; // stay clear of this frame
    for (uint32_t* p = __stack_bottom__; p < limit; ++p)
    {
        *p = 0xC5C5C5C5U;
    }
}

[[gnu::constructor(102)]] void init_board_before_main()
{
    paint_stack();
    chronos_board_init();
}

} // namespace

// picolibc's crt0 references __interrupt_vector; libc.a only has a weak 16-entry default.
extern "C" [[gnu::used, gnu::section(".data.init.enter")]] const handler __interrupt_vector[48] = {
    reinterpret_cast<handler>(__stack), // NOLINT: initial stack pointer slot
    _start,
    fault_handler, fault_handler, fault_handler, fault_handler, fault_handler,
    nullptr, nullptr, nullptr, nullptr,
    fault_handler, fault_handler, nullptr, fault_handler,
    SysTick_Handler,
    unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq,
    TIMER0_IRQHandler, TIMER1_IRQHandler, unused_irq, unused_irq,
    unused_irq, unused_irq, unused_irq, unused_irq,
    unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq,
    unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq, unused_irq,
};

extern "C" [[noreturn]] void _exit(int code)
{
    chronos_board_exit(code);
}

extern "C" uint32_t board_sbrk_calls()
{
    return 0U; // picolibc's malloc is not linked in this firmware (checked from the symbol table)
}
