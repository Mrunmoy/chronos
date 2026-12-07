// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file mps2.hpp
/// @brief Registers of the Arm MPS2 peripherals used by the demo, as emulated by QEMU 8.2
///        (hw/arm/mps2.c: CMSDK APB timers at 0x40000000/0x40001000 on IRQ 8/9, CMSDK UART0 at
///        0x40004000, all clocked from the 25 MHz SYSCLK).

#pragma once

#include <cstdint>

namespace board::mps2
{

inline constexpr uint32_t k_sysclk_hz = 25'000'000U;

/// CMSDK APB timer: 32-bit down-counter, reloads from RELOAD after reaching zero and raises
/// INTSTATUS on that transition.
struct cmsdk_timer
{
    volatile uint32_t ctrl;      ///< bit0 enable, bit3 interrupt enable
    volatile uint32_t value;
    volatile uint32_t reload;
    volatile uint32_t intstatus; ///< read: status, write 1: clear
};

struct cmsdk_uart
{
    volatile uint32_t data;
    volatile uint32_t state; ///< bit0 TX buffer full
    volatile uint32_t ctrl;  ///< bit0 TX enable
    volatile uint32_t intstatus;
    volatile uint32_t bauddiv;
};

struct systick
{
    volatile uint32_t csr; ///< bit0 enable, bit1 interrupt, bit2 processor clock
    volatile uint32_t rvr;
    volatile uint32_t cvr;
    volatile uint32_t calib;
};

inline constexpr uint32_t k_timer_enable = 1U << 0U;
inline constexpr uint32_t k_timer_irq_enable = 1U << 3U;
inline constexpr uint32_t k_timer1_irq = 9U;

// Fixed MMIO addresses of the board; the casts are the only way to name them.
inline cmsdk_timer& timer0()
{
    return *reinterpret_cast<cmsdk_timer*>(0x40000000U); // NOLINT(performance-no-int-to-ptr)
}
inline cmsdk_timer& timer1()
{
    return *reinterpret_cast<cmsdk_timer*>(0x40001000U); // NOLINT(performance-no-int-to-ptr)
}
inline cmsdk_uart& uart0()
{
    return *reinterpret_cast<cmsdk_uart*>(0x40004000U); // NOLINT(performance-no-int-to-ptr)
}
inline systick& sys_tick()
{
    return *reinterpret_cast<systick*>(0xE000E010U); // NOLINT(performance-no-int-to-ptr)
}
inline volatile uint32_t& nvic_iser0()
{
    return *reinterpret_cast<volatile uint32_t*>(0xE000E100U); // NOLINT
}
inline volatile uint32_t& nvic_ispr0()
{
    return *reinterpret_cast<volatile uint32_t*>(0xE000E200U); // NOLINT
}

} // namespace board::mps2
