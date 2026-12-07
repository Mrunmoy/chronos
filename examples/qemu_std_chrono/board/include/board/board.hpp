// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file board.hpp
/// @brief MPS2 board support shared by the QEMU examples.
///
/// chronos_board_init() (called by the kit's reset handler before main) builds the time base:
/// CMSDK TIMER0 as a 25 MHz free-running clocksource, a timekeeper updated from a 10 Hz
/// SysTick interrupt, CMSDK TIMER1 as a one-shot clockevent, and a WFI-based wait
/// environment. It registers them with chronos::compat, so the C library and libstdc++ read
/// Chronos from the first line of main().
///
/// The functions below are the demo's test controls (native Chronos API) and measurements;
/// applications do not need them to read time.

#pragma once

#include <cstdint>

namespace board
{

// ── console (CMSDK UART0) ───────────────────────────────────────

void console_write(const char* text) noexcept;
void console_int(int64_t value) noexcept;

// ── test controls (chronos::timekeeping::timekeeper) ────────────

/// @return chronos::errc as int (0 = ok).
int set_realtime_ns(int64_t unix_ns) noexcept;
int step_realtime_ns(int64_t delta_ns) noexcept;
int set_frequency_ppm(int32_t ppm) noexcept;

// ── measurements ────────────────────────────────────────────────

struct resources
{
    uint32_t stack_size_bytes;
    uint32_t stack_used_bytes; ///< High-water mark from the painted stack.
    uint32_t sbrk_calls;       ///< Heap growth requests (0 means no heap was ever used).
    uint32_t timekeeper_updates;
    uint32_t clockevent_irqs;
};

[[nodiscard]] resources measure() noexcept;

} // namespace board
