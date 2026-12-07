// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Zero-heap build: there is no heap region, and any attempt to grow one is counted, reported
// on the console and refused. The demo prints the count at the end (expected 0).

#include "board/board.hpp"

#include <cerrno>
#include <cstdint>

namespace
{
volatile uint32_t g_sbrk_calls = 0;
}

extern "C" uint32_t board_sbrk_calls()
{
    return g_sbrk_calls;
}

extern "C" void* _sbrk(intptr_t)
{
    g_sbrk_calls = g_sbrk_calls + 1U;
    board::console_write("HEAP: _sbrk called in a zero-heap build\n");
    errno = ENOMEM;
    return reinterpret_cast<void*>(-1); // NOLINT(performance-no-int-to-ptr): sbrk failure value
}
