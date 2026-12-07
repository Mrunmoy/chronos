// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file global_timer.hpp
/// @brief Cortex-A9 MPCore Global Timer clocksource and absolute-compare clockevent.
///
/// Architecture: Arm Cortex-A9 MPCore TRM (DDI0407G) §4.4 "Global timer". 64-bit
/// free-running counter (Counter + Comparator + Control + Interrupt Status). The
/// comparator fires while Counter >= Comparator (r2p0+); past deadlines assert
/// immediately. Control bits: Timer Enable (0), Comp Enable (1), IRQ Enable (2),
/// Auto-increment (3), Prescaler (8-15). Interrupt Status bit 0 is W1C.
///
/// Register access is injected through @p Regs (same pattern as the AArch64
/// generic timer). Hardware bindings use MMIO at PERIPHBASE+0x200.
///
/// Contexts: clocksource read() from any context; clockevent program()/cancel()
/// and on_interrupt() on the same core with the timer IRQ masked or from the
/// handler. PPI 27 is the GIC interrupt for this timer.
///
/// Validated: host logic tests with simulated registers; QEMU vexpress-a9 firmware
/// polls Interrupt Status (and optionally GIC pending) after programming.

#pragma once

#include "chronos/adapters/cortex_a9/mmio.hpp"
#include "chronos/clockevent/clockevent.hpp"
#include "chronos/clocksource/clocksource.hpp"

#include <atomic>
#include <cstdint>

namespace chronos::adapters::cortex_a9
{

inline constexpr uint32_t k_gt_ctrl_timer_enable = 1U << 0U;
inline constexpr uint32_t k_gt_ctrl_comp_enable = 1U << 1U;
inline constexpr uint32_t k_gt_ctrl_irq_enable = 1U << 2U;
inline constexpr uint32_t k_gt_ctrl_auto_inc = 1U << 3U;

/// @brief Clocksource over the 64-bit global count. @p Regs: counter(), frequency().
template <typename Regs>
class global_timer_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    explicit global_timer_clocksource(const Regs& regs, uint32_t width_bits = 64,
                                      uint32_t tolerance_ppm = 100) noexcept
        : m_regs(regs)
    {
        m_info.frequency_hz = regs.frequency();
        m_info.width_bits = width_bits;
        m_info.frequency_tolerance_ppm = tolerance_ppm;
        m_info.flags = ::chronos::clocksource::clocksource_flags::stable |
                       ::chronos::clocksource::clocksource_flags::continues_in_suspend;
    }

    [[nodiscard]] uint64_t read() const noexcept override
    {
        return m_regs.counter();
    }

    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    const Regs& m_regs;
    ::chronos::clocksource::clocksource_info m_info{};
};

/// @brief One-shot absolute compare on the global timer. @p Regs adds set_compare,
///        set_control, clear_status, status().
template <typename Regs>
class global_timer_clockevent final : public clockevent::clockevent_device
{
public:
    explicit global_timer_clockevent(const Regs& regs) noexcept
        : m_regs(regs)
    {
        m_info.source_frequency_hz = regs.frequency();
        m_info.features =
            clockevent::clockevent_features::oneshot | clockevent::clockevent_features::absolute;
        m_info.min_delta_ticks = 1U;
        m_info.max_delta_ticks = uint64_t{1} << 62U;
    }

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override
    {
        return m_info;
    }

    void set_handler(clockevent::clockevent_handler* handler) noexcept override
    {
        m_handler.store(handler, std::memory_order_release);
    }

    [[nodiscard]] errc program(ticks deadline) noexcept override
    {
        const uint64_t now = m_regs.counter();
        if (deadline.value > now && deadline.value - now > m_info.max_delta_ticks)
        {
            return errc::out_of_range;
        }
        // Disable compare while updating the 64-bit comparator (DDI0407G §4.4.2).
        m_regs.set_control(k_gt_ctrl_timer_enable);
        m_regs.set_compare(deadline.value);
        m_regs.clear_status();
        m_regs.set_control(k_gt_ctrl_timer_enable | k_gt_ctrl_comp_enable | k_gt_ctrl_irq_enable);
        return errc::ok;
    }

    void cancel() noexcept override
    {
        m_regs.set_control(k_gt_ctrl_timer_enable);
        m_regs.clear_status();
    }

    /// @brief Timer IRQ / polled-status entry: clear the event flag, then notify.
    void on_interrupt() noexcept
    {
        m_regs.clear_status();
        // Leave timer enabled; drop compare/IRQ so the level does not storm.
        m_regs.set_control(k_gt_ctrl_timer_enable);
        clockevent::clockevent_handler* h = m_handler.load(std::memory_order_acquire);
        if (h != nullptr)
        {
            h->on_clockevent(ticks{m_regs.counter()});
        }
    }

    [[nodiscard]] bool status_asserted() const noexcept
    {
        return m_regs.status();
    }

private:
    const Regs& m_regs;
    clockevent::clockevent_info m_info{};
    std::atomic<clockevent::clockevent_handler*> m_handler{nullptr};
};

#if defined(__arm__) && !defined(__aarch64__)

/// @brief MMIO binding for the Cortex-A9 global timer at @p base (PERIPHBASE+0x200).
class global_timer_mmio
{
public:
    static constexpr uintptr_t k_counter_lo = 0x00U;
    static constexpr uintptr_t k_counter_hi = 0x04U;
    static constexpr uintptr_t k_control = 0x08U;
    static constexpr uintptr_t k_status = 0x0CU;
    static constexpr uintptr_t k_compare_lo = 0x10U;
    static constexpr uintptr_t k_compare_hi = 0x14U;

    constexpr explicit global_timer_mmio(uintptr_t base, uint32_t frequency_hz) noexcept
        : m_base(base)
        , m_frequency_hz(frequency_hz)
    {
    }

    /// @brief Enable the free-running counter (prescaler 0).
    void enable_counter() const noexcept
    {
        detail::reg(m_base + k_control) = k_gt_ctrl_timer_enable;
    }

    [[nodiscard]] uint64_t counter() const noexcept
    {
        // 64-bit read: hi, lo, re-read hi (DDI0407G §4.4.1).
        uint32_t hi = 0;
        uint32_t lo = 0;
        uint32_t hi2 = 0;
        do
        {
            hi = detail::reg(m_base + k_counter_hi);
            lo = detail::reg(m_base + k_counter_lo);
            hi2 = detail::reg(m_base + k_counter_hi);
        } while (hi != hi2);
        return (static_cast<uint64_t>(hi) << 32U) | lo;
    }

    [[nodiscard]] uint32_t frequency() const noexcept
    {
        return m_frequency_hz;
    }

    void set_compare(uint64_t cval) const noexcept
    {
        detail::reg(m_base + k_compare_lo) = static_cast<uint32_t>(cval);
        detail::reg(m_base + k_compare_hi) = static_cast<uint32_t>(cval >> 32U);
    }

    void set_control(uint32_t ctl) const noexcept
    {
        detail::reg(m_base + k_control) = ctl;
    }

    void clear_status() const noexcept
    {
        detail::reg(m_base + k_status) = 1U;
    }

    [[nodiscard]] bool status() const noexcept
    {
        return (detail::reg(m_base + k_status) & 1U) != 0U;
    }

private:
    uintptr_t m_base;
    uint32_t m_frequency_hz;
};

#endif // __arm__ && !__aarch64__

} // namespace chronos::adapters::cortex_a9
