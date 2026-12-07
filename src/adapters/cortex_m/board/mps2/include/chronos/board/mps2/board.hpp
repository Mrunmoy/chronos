// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file board.hpp
/// @brief MPS2 (AN385/AN386/AN500) board kit for QEMU firmware: startup, linker script, CMSDK
///        UART0 console, register layouts (registers.hpp) and semihosting exit.
///
/// Targets (bare-metal Arm builds of the Chronos tree; src/adapters/cortex_m/board/mps2):
/// * `chronos::board_mps2`: vector table and reset handler (startup.c), linker script mps2.ld,
///   newlib-nano without start files, plus default board hooks. Call
///   `chronos_mps2_firmware(<target>)` to apply the linker script and produce <target>.elf with
///   a map file. Provide `int main()`; the reset handler paints the stack (for high-water
///   measurement), copies .data, zeroes .bss, enables the FPU when built for one, runs static
///   constructors, then `chronos_board_init()`, `main()` and `chronos_board_exit(status)`.
///   Unhandled exceptions call `chronos_board_fault()`.
/// * The default hooks (semihosting.cpp) start the UART and turn main's return value into the
///   QEMU exit status (0 success, 1 failure) through semihosting. Firmware that must not
///   contain semihosting defines all three hooks itself (C linkage) and the defaults are never
///   linked.
/// * `chronos::board_mps2_console`: the console and register helpers alone, for firmware that
///   uses another C runtime start-up (e.g. picolibc's crt0).
///
/// Override any weak handler by defining it with C linkage (`SysTick_Handler`,
/// `TIMER0_IRQHandler`, `TIMER1_IRQHandler`, ...). The stack is the .stack region at the start
/// of RAM (STACK_SIZE in mps2.ld, 8 KiB), so an overflow faults instead of corrupting data.
/// Run with:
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

/// @brief Terminate QEMU through semihosting (SYS_EXIT). Never returns. Linking it brings in a
///        semihosting trap instruction.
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
