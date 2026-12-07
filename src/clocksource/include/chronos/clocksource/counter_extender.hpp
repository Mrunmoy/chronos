// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file counter_extender.hpp
/// @brief Extension of narrow hardware counters to 64-bit monotonic tick timelines.
///
/// Two strategies, with different and explicit correctness conditions:
///
/// * @ref software_extender: observation-based. Correct only if consecutive observations are
///   less than one full counter period apart (see clocksource_info::max_observation_interval).
///   A longer gap silently loses whole periods; that is a physical limit, not a defect, and
///   cannot be detected from the counter alone.
/// * @ref overflow_extender: interrupt-assisted. The counter's overflow interrupt increments the
///   upper word, and readers resolve the race between a wrap and its pending interrupt using the
///   hardware pending flag. Correct only if the overflow ISR runs (increment and flag clear)
///   within HALF a counter period of each wrap: a reader that sees the pending flag classifies
///   the low value by which half of the period it is in, so a wrap whose ISR is still pending
///   once the counter has passed the half-period point is read as "before the wrap" and the
///   result is one period behind. Readers must not preempt the overflow ISR (see
///   overflow_extender).

#pragma once

#include "chronos/core/arithmetic.hpp"

#include <atomic>
#include <cstdint>

namespace chronos::clocksource
{

/// @brief Observation-based extension. Single-context: one caller (or a caller-serialised set).
class software_extender
{
public:
    /// @param width_bits Significant counter bits (1..64).
    constexpr explicit software_extender(uint32_t width_bits) noexcept
        : m_mask(core::counter_mask(width_bits))
    {
    }

    /// @brief Fold a raw reading into the 64-bit timeline and return the extended value.
    /// @warning Precondition: less than one full counter period since the previous call.
    [[nodiscard]] constexpr uint64_t extend(uint64_t raw) noexcept
    {
        const uint64_t masked = raw & m_mask;
        m_extended += core::counter_delta(masked, m_last_raw, m_mask);
        m_last_raw = masked;
        return m_extended;
    }

    /// @brief Last value returned by extend().
    [[nodiscard]] constexpr uint64_t last() const noexcept
    {
        return m_extended;
    }

private:
    uint64_t m_mask;
    uint64_t m_last_raw{0};
    uint64_t m_extended{0};
};

/// @brief Hardware hooks for @ref overflow_extender.
class overflow_counter_hw
{
public:
    /// @brief Raw low counter value, normalised to count up.
    [[nodiscard]] virtual uint32_t read_low() const noexcept = 0;
    /// @brief True when an overflow has occurred whose interrupt has not yet been serviced.
    [[nodiscard]] virtual bool overflow_pending() const noexcept = 0;

protected:
    ~overflow_counter_hw() = default;
};

/// @brief Interrupt-assisted extension of a counter up to 32 bits wide.
///
/// on_overflow() runs in the overflow ISR (it must also clear the pending flag, in that order:
/// increment first, then clear).
///
/// Preconditions (not detectable from the counter, so violations are silent):
/// * The overflow ISR runs within half a counter period (2^(width-1) ticks) of each wrap. If
///   the pending flag is still set once the low value has reached the half-period point, read()
///   assumes the read preceded the wrap and returns a value one period behind.
/// * read() is lock-free and callable from threads and from interrupts of lower priority than
///   the overflow ISR. It must not be called from a context that preempts the overflow ISR:
///   between the hardware clearing (or the ISR clearing) the pending flag and the period
///   increment becoming visible, such a reader would return a value one period behind. On
///   hardware that clears the flag on exception entry (e.g. Cortex-M SysTick) this window spans
///   the whole ISR prologue.
class overflow_extender
{
public:
    /// @param hw Counter hooks; must outlive this object.
    /// @param width_bits Counter width (1..32).
    constexpr overflow_extender(const overflow_counter_hw& hw, uint32_t width_bits) noexcept
        : m_hw(hw)
        , m_width(width_bits)
        , m_mask(core::counter_mask(width_bits))
    {
    }

    /// @brief Overflow ISR hook; increments the period count.
    void on_overflow() noexcept
    {
        // Single writer (the ISR): load+store avoids RMW instructions absent on ARMv6-M.
        m_periods.store(m_periods.load(std::memory_order_relaxed) + 1U, std::memory_order_release);
    }

    /// @brief Return the 64-bit extended counter.
    [[nodiscard]] uint64_t read() const noexcept
    {
        uint32_t periods = 0;
        uint64_t low = 0;
        bool pending = false;
        do
        {
            periods = m_periods.load(std::memory_order_acquire);
            low = m_hw.read_low() & m_mask;
            pending = m_hw.overflow_pending();
        } while (periods != m_periods.load(std::memory_order_acquire));

        // A pending overflow with a small low value means the wrap happened before our read
        // but its ISR has not run yet. A large low value means the read preceded the wrap.
        // Half-period point is 2^(width-1): low in [0, 2^(width-1) - 1] still counts as after
        // the wrap (inclusive of mask>>1 == 2^(width-1)-1). Using strict < (mask>>1) skipped
        // the last lower-half tick and never resolved width=1 (mask>>1 == 0).
        if (pending && low <= (m_mask >> 1U))
        {
            ++periods;
        }
        return (static_cast<uint64_t>(periods) << m_width) | low;
    }

private:
    const overflow_counter_hw& m_hw;
    uint32_t m_width;
    uint64_t m_mask;
    std::atomic<uint32_t> m_periods{0};
};

} // namespace chronos::clocksource
