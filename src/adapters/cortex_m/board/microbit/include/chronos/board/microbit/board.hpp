// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file board.hpp
/// @brief Minimal BBC micro:bit (nRF51822, Cortex-M0, Armv6-M) kit for QEMU `-M microbit`
///        firmware: UART console, semihosting exit and a TIMER0-based reference counter.
///
/// Reuses the MPS2 startup.c (vector table, reset handler); only SysTick and fault vectors are
/// meaningful here. Peripheral addresses follow the nRF51 Series Reference Manual v3.0 as
/// modelled by QEMU's hw/arm/nrf51_soc.c: UART0 0x40002000, TIMER0 0x40008000, 16 MHz HFCLK.

#pragma once

#include <cstdint>

namespace chronos::board::microbit
{

inline constexpr uint32_t k_cpu_hz = 16'000'000U;

void uart_init() noexcept;
void uart_write(const char* text) noexcept;
void uart_write_i64(int64_t value) noexcept;
[[noreturn]] void exit(int status) noexcept;

/// @brief TIMER0 in 32-bit timer mode at 16 MHz, read via the CAPTURE[0] task.
void reference_start() noexcept;
[[nodiscard]] uint32_t reference_count() noexcept;

} // namespace chronos::board::microbit
