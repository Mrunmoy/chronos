// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Default board hooks for startup.c: UART console, and QEMU exit through semihosting. A
// separate archive member, so firmware that defines its own chronos_board_init/exit/fault
// (e.g. the standard-library examples, which must contain no semihosting trap) never links it.

#include "chronos/board/mps2/board.hpp"

#include <cstdint>

namespace chronos::board::mps2
{

void exit(int status) noexcept
{
    // Semihosting SYS_EXIT (0x18) with ADP_Stopped_ApplicationExit (0x20026) or
    // ADP_Stopped_RunTimeErrorUnknown (0x20023); QEMU maps these to exit status 0 / 1.
    const uint32_t reason = (status == 0) ? 0x20026U : 0x20023U;
    const uint32_t op = 0x18U;
    __asm volatile("mov r0, %0\n\tmov r1, %1\n\tbkpt 0xAB" : : "r"(op), "r"(reason) : "r0", "r1", "memory");
    for (;;)
    {
    }
}

} // namespace chronos::board::mps2

// C entry points used by startup.c.
extern "C" void chronos_board_init() noexcept
{
    chronos::board::mps2::uart_init();
}

extern "C" void chronos_board_exit(int status) noexcept
{
    chronos::board::mps2::exit(status);
}

extern "C" void chronos_board_fault() noexcept
{
    chronos::board::mps2::uart_write("\nCHRONOS-QEMU FAIL: unexpected exception\n");
    chronos::board::mps2::exit(1);
}
