// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file board.hpp
/// @brief Minimal MPS2 (AN385/AN386/AN500) board kit for QEMU firmware: startup, linker
///        script, CMSDK UART0 console and semihosting exit.
///
/// Reuse: link the `chronos::board_mps2` target (available in bare-metal Arm builds of the
/// Chronos tree; see src/adapters/cortex_m/board/mps2/CMakeLists.txt) and call
/// `chronos_mps2_firmware(<target>)` to add the linker script and produce <target>.elf. Provide
/// `int main()`; startup.c runs it after .data/.bss/FPU/static-constructor setup and turns
/// its return value into the QEMU exit status (0 success, 1 failure) via semihosting. Override
/// any weak handler by defining it with C linkage (`SysTick_Handler`,
/// `TIMER0_IRQHandler`, ...). Run with:
///
///     qemu-system-arm -M mps2-an385 -nographic -semihosting-config enable=on,target=native
///         -kernel fw.elf
///
/// Memory map and interrupt numbers follow ARM AN385 (DAI 0385D) as modelled by QEMU's
/// hw/arm/mps2.c: code SSRAM at 0x00000000, data SSRAM at 0x20000000, CMSDK UART0 at
/// 0x40004000, CMSDK timers at 0x40000000 (IRQ 8) and 0x40001000 (IRQ 9); SYSCLK 25 MHz.

#pragma once

#include <cstdint>

namespace chronos::board::mps2
{

inline constexpr uint32_t k_sysclk_hz = 25'000'000U;
inline constexpr uintptr_t k_uart0_base = 0x4000'4000U;
inline constexpr uintptr_t k_timer0_base = 0x4000'0000U;
inline constexpr uintptr_t k_timer1_base = 0x4000'1000U;
inline constexpr uint32_t k_timer0_irq = 8U;
inline constexpr uint32_t k_timer1_irq = 9U;

void uart_init() noexcept;
void uart_write(const char* text) noexcept;
void uart_write_u64(uint64_t value) noexcept;
void uart_write_i64(int64_t value) noexcept;

/// @brief Terminate QEMU through semihosting (SYS_EXIT). Never returns.
[[noreturn]] void exit(int status) noexcept;

/// @brief Free-running 32-bit up-count derived from a CMSDK timer (no interrupt); used as an
///        independent time reference by validation firmware.
class free_running_timer
{
public:
    explicit constexpr free_running_timer(uintptr_t base) noexcept
        : m_base(base)
    {
    }
    void start() const noexcept;
    [[nodiscard]] uint32_t count() const noexcept;

private:
    uintptr_t m_base;
};

} // namespace chronos::board::mps2
