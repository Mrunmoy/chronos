// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file cmsdk_timer.hpp
/// @brief Reference compare_timer binding for the ARM CMSDK APB timer (MPS2 boards, QEMU).
///
/// The CMSDK timer is a 32-bit down-counter that interrupts when it reaches zero, so the binding
/// arms it relative: VALUE = deadline - now. It must be clocked at the paired clocksource's rate
/// (on MPS2, PCLK = SYSCLK = SysTick processor clock). Programming skew only makes expiry later;
/// compare_clockevent re-arms if it is ever early.
///
/// Register layout: ARM CoreLink CMSDK (DDI 0479C), APB timer: CTRL 0x00, VALUE 0x04,
/// RELOAD 0x08, INTSTATUS/INTCLEAR 0x0C.
///
/// Validated on QEMU mps2-an385/an386/an500 (TIMER0 at 0x40000000, IRQ 8).

#pragma once

#include "chronos/adapters/cortex_m/compare_clockevent.hpp"
#include "chronos/adapters/cortex_m/mmio.hpp"

#include <cstdint>

namespace chronos::adapters::cortex_m
{

class cmsdk_timer final : public compare_timer
{
public:
    static constexpr uintptr_t k_ctrl = 0x00U;
    static constexpr uintptr_t k_value = 0x04U;
    static constexpr uintptr_t k_reload = 0x08U;
    static constexpr uintptr_t k_intclear = 0x0CU;
    static constexpr uint32_t k_ctrl_enable = 1U << 0U;
    static constexpr uint32_t k_ctrl_irq_enable = 1U << 3U;

    constexpr cmsdk_timer(uintptr_t base, uint32_t irq) noexcept
        : m_base(base)
        , m_irq(irq)
    {
    }

    /// @brief Stop the timer and enable its NVIC line.
    void init(uint8_t priority) const noexcept
    {
        detail::reg(m_base + k_ctrl) = 0U;
        detail::reg(m_base + k_intclear) = 1U;
        nvic_mmio::set_priority(m_irq, priority);
        nvic_mmio::clear_pending(m_irq);
        nvic_mmio::enable(m_irq);
    }

    void arm(uint64_t deadline, uint64_t now) noexcept override
    {
        const uint64_t delta = deadline - now;
        const auto value = static_cast<uint32_t>((delta > 0xFFFF'FFFFU) ? 0xFFFF'FFFFU : delta);
        detail::reg(m_base + k_ctrl) = 0U;
        detail::reg(m_base + k_reload) = value;
        detail::reg(m_base + k_value) = value;
        detail::reg(m_base + k_intclear) = 1U;
        nvic_mmio::clear_pending(m_irq);
        detail::reg(m_base + k_ctrl) = k_ctrl_enable | k_ctrl_irq_enable;
    }

    void disarm() noexcept override
    {
        detail::reg(m_base + k_ctrl) = 0U;
        detail::reg(m_base + k_intclear) = 1U;
        nvic_mmio::clear_pending(m_irq);
    }

    void trigger() noexcept override
    {
        nvic_mmio::set_pending(m_irq);
    }

    void acknowledge() noexcept override
    {
        // One-shot: stop so the reload does not interrupt again.
        detail::reg(m_base + k_ctrl) = 0U;
        detail::reg(m_base + k_intclear) = 1U;
    }

    [[nodiscard]] uint64_t max_delta_ticks() const noexcept override
    {
        return 0xFFFF'FFFFU;
    }

private:
    uintptr_t m_base;
    uint32_t m_irq;
};

} // namespace chronos::adapters::cortex_m
