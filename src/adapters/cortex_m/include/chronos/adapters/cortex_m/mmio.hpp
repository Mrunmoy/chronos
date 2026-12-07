// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file mmio.hpp
/// @brief Thin memory-mapped register bindings for Armv6-M/Armv7-M system peripherals.
///
/// These are the only Chronos types that touch hardware addresses. Each is a plain struct with
/// volatile accesses at the architectural addresses (Armv7-M ARM DDI 0403E, B3.2 / C1.8;
/// Armv6-M ARM DDI 0419E, B3.3). Integrators that use a HAL (Hephaestus, CMSIS, vendor SDK) can
/// supply their own binding with the same member functions instead.
///
/// Compiles on any target (so the adapter logic is host-testable); executing it is only
/// meaningful on a Cortex-M core.

#pragma once

#include <cstdint>

namespace chronos::adapters::cortex_m
{

namespace detail
{
[[nodiscard]] inline volatile uint32_t& reg(uintptr_t address) noexcept
{
    return *reinterpret_cast<volatile uint32_t*>(address);
}
} // namespace detail

/// @brief SysTick (0xE000E010) and ICSR.PENDSTSET.
struct systick_mmio
{
    static constexpr uintptr_t k_ctrl = 0xE000'E010U;
    static constexpr uintptr_t k_load = 0xE000'E014U;
    static constexpr uintptr_t k_val = 0xE000'E018U;
    static constexpr uintptr_t k_icsr = 0xE000'ED04U;
    static constexpr uint32_t k_ctrl_enable = 1U << 0U;
    static constexpr uint32_t k_ctrl_tickint = 1U << 1U;
    static constexpr uint32_t k_ctrl_clksource_cpu = 1U << 2U;
    static constexpr uint32_t k_icsr_pendstset = 1U << 26U;

    /// @brief Program LOAD, clear VAL and start with the exception enabled.
    void configure(uint32_t reload, bool processor_clock = true) const noexcept
    {
        detail::reg(k_ctrl) = 0U;
        detail::reg(k_load) = reload;
        detail::reg(k_val) = 0U;
        detail::reg(k_ctrl) = k_ctrl_enable | k_ctrl_tickint | (processor_clock ? k_ctrl_clksource_cpu : 0U);
    }

    [[nodiscard]] uint32_t reload() const noexcept
    {
        return detail::reg(k_load);
    }
    [[nodiscard]] uint32_t current() const noexcept
    {
        return detail::reg(k_val);
    }
    [[nodiscard]] bool wrap_pending() const noexcept
    {
        return (detail::reg(k_icsr) & k_icsr_pendstset) != 0U;
    }
};

/// @brief DWT cycle counter (Armv7-M only; absent on Armv6-M).
struct dwt_mmio
{
    static constexpr uintptr_t k_demcr = 0xE000'EDFCU;
    static constexpr uintptr_t k_ctrl = 0xE000'1000U;
    static constexpr uintptr_t k_cyccnt = 0xE000'1004U;
    static constexpr uintptr_t k_lar = 0xE000'1FB0U; // CoreSight lock access (Cortex-M7)
    static constexpr uint32_t k_demcr_trcena = 1U << 24U;
    static constexpr uint32_t k_ctrl_cyccntena = 1U << 0U;
    static constexpr uint32_t k_ctrl_nocyccnt = 1U << 25U;
    static constexpr uint32_t k_lar_key = 0xC5AC'CE55U;

    /// @return false when the implementation has no cycle counter (DWT_CTRL.NOCYCCNT).
    [[nodiscard]] bool enable() const noexcept
    {
        detail::reg(k_demcr) = detail::reg(k_demcr) | k_demcr_trcena;
        detail::reg(k_lar) = k_lar_key;
        if ((detail::reg(k_ctrl) & k_ctrl_nocyccnt) != 0U)
        {
            return false;
        }
        detail::reg(k_ctrl) = detail::reg(k_ctrl) | k_ctrl_cyccntena;
        return true;
    }

    [[nodiscard]] uint32_t cycles() const noexcept
    {
        return detail::reg(k_cyccnt);
    }
};

/// @brief NVIC pending/enable registers.
struct nvic_mmio
{
    static constexpr uintptr_t k_iser = 0xE000'E100U;
    static constexpr uintptr_t k_icer = 0xE000'E180U;
    static constexpr uintptr_t k_ispr = 0xE000'E200U;
    static constexpr uintptr_t k_icpr = 0xE000'E280U;
    static constexpr uintptr_t k_ipr = 0xE000'E400U;

    static void enable(uint32_t irq) noexcept
    {
        detail::reg(k_iser + (4U * (irq / 32U))) = 1U << (irq % 32U);
    }
    static void set_pending(uint32_t irq) noexcept
    {
        detail::reg(k_ispr + (4U * (irq / 32U))) = 1U << (irq % 32U);
    }
    static void clear_pending(uint32_t irq) noexcept
    {
        detail::reg(k_icpr + (4U * (irq / 32U))) = 1U << (irq % 32U);
    }
    /// @brief Set priority byte (upper implemented bits are significant). Word access only,
    ///        as Armv6-M requires.
    static void set_priority(uint32_t irq, uint8_t priority) noexcept
    {
        volatile uint32_t& word = detail::reg(k_ipr + (4U * (irq / 4U)));
        const uint32_t shift = 8U * (irq % 4U);
        word = (word & ~(0xFFU << shift)) | (static_cast<uint32_t>(priority) << shift);
    }
};

/// @brief System handler priority for SysTick (SHPR3[31:24]).
inline void set_systick_priority(uint8_t priority) noexcept
{
    volatile uint32_t& shpr3 = detail::reg(0xE000'ED20U);
    shpr3 = (shpr3 & 0x00FF'FFFFU) | (static_cast<uint32_t>(priority) << 24U);
}

} // namespace chronos::adapters::cortex_m
