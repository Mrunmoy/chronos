// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file systick.hpp
/// @brief Clocksources built on the Cortex-M SysTick 24-bit down-counter.
///
/// SysTick counts down from LOAD to 0 and reloads, raising the SysTick exception once per
/// period of LOAD + 1 ticks. Both classes normalise it to an up-counting value (LOAD - VAL) and
/// extend it with a period count incremented from the SysTick exception, resolving the race
/// between a wrap and its not yet serviced exception with the ICSR.PENDSTSET flag:
///
/// * @ref systick_overflow_hw: hooks for clocksource::overflow_extender when LOAD = 0xFFFFFF
///   (period 2^24), wrapped into a clocksource by @ref overflow_extended_clocksource.
/// * @ref systick_clocksource: any LOAD (typically the RTOS tick period), extended as
///   periods * (LOAD + 1) + (LOAD - VAL) with a 64-bit period count.
///
/// Register access is injected through a @p Regs binding (see mmio.hpp for the memory-mapped
/// one) providing `uint32_t reload() const`, `uint32_t current() const` and
/// `bool wrap_pending() const` (ICSR.PENDSTSET). COUNTFLAG is never used: reading it clears it.
///
/// Required capabilities: a SysTick timer clocked at a known rate (CLKSOURCE=1 processor clock
/// or the implementation-defined reference clock); all Cortex-M profiles (M0/M0+ included when
/// the vendor implemented SysTick).
///
/// Contexts and limits (single core):
/// * on_systick() runs in the SysTick exception; the integrator calls it from SysTick_Handler
///   (or from the RTOS tick hook that runs in that handler). It must run within half a period
///   of each wrap: a reader that sees PENDSTSET with an up-count past half a period assumes it
///   read VAL before the wrap (the same rule as clocksource::overflow_extender).
/// * read() may be called from thread mode and from exceptions with lower priority than
///   SysTick. It must not be called from an exception that preempts SysTick_Handler: hardware
///   clears PENDSTSET on exception entry, before on_systick() increments the period count, and a
///   reader in that window would be one period behind. Give SysTick the highest priority of
///   any Chronos reader, or read from such contexts through a timekeeper try_* reader that was
///   updated from a lower priority.
/// * SMP: SysTick is per core; values are not comparable across cores (per_cpu flag).
///
/// Validated: host unit tests against a simulated SysTick (wraps, pending races, reloads) and
/// on QEMU mps2-an385/an386/an500 firmware running a timekeeper on both classes (ctest label
/// "qemu").

#pragma once

#include "chronos/clocksource/clocksource.hpp"
#include "chronos/clocksource/counter_extender.hpp"
#include "chronos/core/seqlock.hpp"

#include <cstdint>

namespace chronos::adapters::cortex_m
{

inline constexpr uint32_t k_systick_max_reload = 0x00FF'FFFFU;

/// @brief clocksource::overflow_counter_hw hooks for SysTick with LOAD = 0xFFFFFF.
template <typename Regs>
class systick_overflow_hw final : public ::chronos::clocksource::overflow_counter_hw
{
public:
    explicit constexpr systick_overflow_hw(const Regs& regs) noexcept
        : m_regs(regs)
    {
    }

    [[nodiscard]] uint32_t read_low() const noexcept override
    {
        return k_systick_max_reload - m_regs.current();
    }

    [[nodiscard]] bool overflow_pending() const noexcept override
    {
        return m_regs.wrap_pending();
    }

private:
    const Regs& m_regs;
};

/// @brief clocksource view of a clocksource::overflow_extender (any narrow counter).
class overflow_extended_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    /// @param extender Must outlive this object.
    /// @param info Description of the extended counter (width = low width + 32 at most).
    constexpr overflow_extended_clocksource(const ::chronos::clocksource::overflow_extender& extender,
                                            const ::chronos::clocksource::clocksource_info& info) noexcept
        : m_extender(extender)
        , m_info(info)
    {
    }

    [[nodiscard]] uint64_t read() const noexcept override
    {
        return m_extender.read() & m_info.mask();
    }

    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    const ::chronos::clocksource::overflow_extender& m_extender;
    ::chronos::clocksource::clocksource_info m_info;
};

/// @brief SysTick clocksource for an arbitrary reload value.
template <typename Regs>
class systick_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    /// @param regs Register binding; must outlive this object.
    /// @param frequency_hz SysTick input clock.
    /// @param tolerance_ppm Oscillator tolerance.
    constexpr systick_clocksource(const Regs& regs, uint64_t frequency_hz, uint32_t tolerance_ppm = 100) noexcept
        : m_regs(regs)
    {
        m_info.frequency_hz = frequency_hz;
        m_info.width_bits = 64U;
        m_info.direction = ::chronos::clocksource::count_direction::down;
        m_info.flags = ::chronos::clocksource::clocksource_flags::per_cpu;
        m_info.frequency_tolerance_ppm = tolerance_ppm;
    }

    /// @brief Latch the reload value. Call after SysTick is configured and before use; LOAD must
    ///        not change afterwards.
    void start() noexcept
    {
        m_reload = m_regs.reload() & k_systick_max_reload;
    }

    /// @brief SysTick exception hook: one more period elapsed.
    void on_systick() noexcept
    {
        m_periods_shadow += 1U;
        m_periods.write(m_periods_shadow);
    }

    [[nodiscard]] uint64_t read() const noexcept override
    {
        uint64_t periods = 0;
        uint32_t val = 0;
        bool pending = false;
        for (;;)
        {
            const uint32_t seq = m_periods.read_begin();
            periods = m_periods.load();
            val = m_regs.current();
            pending = m_regs.wrap_pending();
            if (m_periods.read_valid(seq))
            {
                break;
            }
        }
        const uint64_t period = static_cast<uint64_t>(m_reload) + 1U;
        const uint64_t low = (val <= m_reload) ? m_reload - val : 0U;
        // Pending with a small value: the wrap happened before VAL was read but its exception has
        // not run yet. Pending with a large value: VAL was read before the wrap.
        if (pending && low < period / 2U)
        {
            ++periods;
        }
        return (periods * period) + low;
    }

    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

    [[nodiscard]] uint32_t reload() const noexcept
    {
        return m_reload;
    }

private:
    const Regs& m_regs;
    ::chronos::clocksource::clocksource_info m_info{};
    uint32_t m_reload{k_systick_max_reload};
    uint64_t m_periods_shadow{0};
    // 64-bit period count published to readers without 64-bit atomics (ARMv6-M has none).
    core::seqlock<uint64_t> m_periods;
};

} // namespace chronos::adapters::cortex_m
