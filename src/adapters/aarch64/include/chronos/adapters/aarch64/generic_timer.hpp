// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file generic_timer.hpp
/// @brief Arm Generic Timer (Armv8-A AArch64) clocksource and virtual-timer clockevent.
///
/// Architecture reference: Arm ARM DDI 0487 (K.a), chapter D11 "The Generic Timer in AArch64
/// state": CNTVCT_EL0 (virtual count, at least 56 bits, 64 bits from Armv8.6), CNTFRQ_EL0
/// (frequency programmed by firmware), CNTV_CVAL_EL0 / CNTV_CTL_EL0 (virtual timer compare and
/// control: ENABLE bit 0, IMASK bit 1, ISTATUS bit 2). The condition fires while
/// CNTVCT - CVAL >= 0, so a compare value in the past fires immediately.
///
/// Register access is injected through @p Regs; the bindings below use MRS/MSR and are only
/// declared when compiling for AArch64:
/// * @ref el0_counter_registers: CNTVCT_EL0 / CNTFRQ_EL0, readable from EL0 when the kernel sets
///   CNTKCTL_EL1.EL0VCTEN (Linux does). Enough for the clocksource in user space.
/// * @ref el1_virtual_timer_registers: adds CNTV_CVAL_EL0 / CNTV_CTL_EL0 for kernels/bare metal
///   running at EL1 (Linux user space traps these).
///
/// Contexts: clocksource read() from any context and any core (the generic timer is a
/// system-wide count; no per_cpu flag). An ISB precedes the counter read so it is not
/// speculated ahead of earlier instructions. The clockevent is per core (each core has its own
/// virtual timer, PPI 27); on_interrupt() is called from that core's timer IRQ handler and
/// program()/cancel() from the same core with the IRQ masked or from the handler.
///
/// Validated: clocksource read path in Linux user space under qemu-aarch64 (aarch64-linux
/// preset), compared with CLOCK_MONOTONIC_RAW; clockevent logic host-tested with simulated
/// registers. The EL1 timer bindings are compile-checked only (no EL1 runtime here).

#pragma once

#include "chronos/clockevent/clockevent.hpp"
#include "chronos/clocksource/clocksource.hpp"

#include <atomic>
#include <cstdint>

namespace chronos::adapters::aarch64
{

#if defined(__aarch64__)

struct el0_counter_registers
{
    [[nodiscard]] uint64_t counter() const noexcept
    {
        uint64_t v = 0;
        __asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(v)::"memory");
        return v;
    }
    [[nodiscard]] uint64_t frequency() const noexcept
    {
        uint64_t v = 0;
        __asm volatile("mrs %0, cntfrq_el0" : "=r"(v));
        return v;
    }
};

struct el1_virtual_timer_registers : el0_counter_registers
{
    void set_compare(uint64_t cval) const noexcept
    {
        __asm volatile("msr cntv_cval_el0, %0\n\tisb" ::"r"(cval) : "memory");
    }
    void set_control(uint64_t ctl) const noexcept
    {
        __asm volatile("msr cntv_ctl_el0, %0\n\tisb" ::"r"(ctl) : "memory");
    }
};

#endif // __aarch64__

inline constexpr uint64_t k_ctl_enable = 1U << 0U;
inline constexpr uint64_t k_ctl_imask = 1U << 1U;

/// @brief Clocksource over the virtual count. @p Regs: counter(), frequency().
template <typename Regs>
class generic_timer_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    /// @param width_bits Implemented count width (56 minimum; 64 on Armv8.6+).
    explicit generic_timer_clocksource(const Regs& regs, uint32_t width_bits = 56,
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
        return m_regs.counter() & m_info.mask();
    }

    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    const Regs& m_regs;
    ::chronos::clocksource::clocksource_info m_info{};
};

/// @brief One-shot clockevent on the virtual timer. @p Regs adds set_compare(), set_control().
template <typename Regs>
class generic_timer_clockevent final : public clockevent::clockevent_device
{
public:
    explicit generic_timer_clockevent(const Regs& regs) noexcept
        : m_regs(regs)
    {
        m_info.source_frequency_hz = regs.frequency();
        m_info.features = clockevent::clockevent_features::oneshot | clockevent::clockevent_features::absolute;
        m_info.min_delta_ticks = 1U;
        m_info.max_delta_ticks = uint64_t{1} << 55U;
    }

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override
    {
        return m_info;
    }

    void set_handler(clockevent::clockevent_handler* handler) noexcept override
    {
        m_handler.store(handler, std::memory_order_release);
    }

    /// Absolute compare: no programming skew, and the hardware condition (CNTVCT >= CVAL) makes a
    /// past deadline fire immediately.
    [[nodiscard]] errc program(ticks deadline) noexcept override
    {
        const uint64_t now = m_regs.counter();
        if (deadline.value > now && deadline.value - now > m_info.max_delta_ticks)
        {
            return errc::out_of_range;
        }
        m_regs.set_compare(deadline.value);
        m_regs.set_control(k_ctl_enable);
        return errc::ok;
    }

    void cancel() noexcept override
    {
        m_regs.set_control(0U);
    }

    /// @brief Virtual timer IRQ handler body: mask the level-sensitive condition, then notify.
    void on_interrupt() noexcept
    {
        m_regs.set_control(k_ctl_enable | k_ctl_imask);
        clockevent::clockevent_handler* h = m_handler.load(std::memory_order_acquire);
        if (h != nullptr)
        {
            h->on_clockevent(ticks{m_regs.counter()});
        }
    }

private:
    const Regs& m_regs;
    clockevent::clockevent_info m_info{};
    std::atomic<clockevent::clockevent_handler*> m_handler{nullptr};
};

} // namespace chronos::adapters::aarch64
