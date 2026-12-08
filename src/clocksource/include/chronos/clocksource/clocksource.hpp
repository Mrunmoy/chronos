// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file clocksource.hpp
/// @brief Free-running hardware counter abstraction ("what time is it").
///
/// A clocksource only reads a counter. Generating interrupts at a future time is the job of a
/// separate @ref chronos::clockevent::clockevent_device, even when both live in one peripheral.

#pragma once

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::clocksource
{

/// @brief Counting direction of the hardware register.
enum class count_direction : uint8_t
{
    up,
    down, ///< Normalised by the source: read() always returns an up-counting value.
};

/// @brief Capability flags.
enum class clocksource_flags : uint32_t
{
    none = 0,
    continues_in_suspend = 1U << 0U, ///< Counter keeps running while the system is suspended.
    frequency_may_change = 1U << 1U, ///< Rate can change at runtime; report each change through
                                     ///< timekeeping::timekeeper::set_source_frequency().
    hardware_capture = 1U << 2U,     ///< Peripheral can latch the counter on an external event.
    per_cpu = 1U << 3U,              ///< Values are not comparable across cores.
    stable = 1U << 4U,               ///< Crystal/TCXO-derived; suitable for timekeeping.
};

[[nodiscard]] constexpr clocksource_flags operator|(clocksource_flags a,
                                                    clocksource_flags b) noexcept
{
    return static_cast<clocksource_flags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr bool has_flag(clocksource_flags set, clocksource_flags f) noexcept
{
    return (static_cast<uint32_t>(set) & static_cast<uint32_t>(f)) != 0U;
}

/// @brief Static description of a counter.
struct clocksource_info
{
    uint64_t frequency_hz{0}; ///< Nominal counting rate.
    uint32_t width_bits{64};  ///< Significant bits returned by read() (1..64).
    count_direction direction{count_direction::up};
    clocksource_flags flags{clocksource_flags::none};
    nanoseconds read_latency{0};           ///< Typical cost of one read() (informational).
    uint32_t frequency_tolerance_ppm{100}; ///< Worst-case oscillator tolerance.

    /// @brief Counter mask for wrap-safe deltas.
    [[nodiscard]] constexpr uint64_t mask() const noexcept
    {
        return core::counter_mask(width_bits);
    }

    /// @brief Resolution of one tick, rounded up.
    [[nodiscard]] constexpr nanoseconds resolution() const noexcept
    {
        return nanoseconds{
            static_cast<int64_t>(core::ticks_to_ns(1U, frequency_hz, rounding::up).value_or(0U))};
    }

    /// @brief Longest interval over which two readings unambiguously determine elapsed ticks.
    ///
    /// Software wrap handling needs at least one observation per (mask) ticks; this is that
    /// interval at the worst-case (fastest) oscillator rate, so callers must observe the counter
    /// strictly more often than this.
    ///
    /// Contract: returns nanoseconds::max() when the counter is too wide to wrap in int64 ns,
    /// when frequency_hz is 0, or when extreme frequency/tolerance inputs would overflow the
    /// intermediate unsigned fast_hz computation.
    [[nodiscard]] constexpr nanoseconds max_observation_interval() const noexcept
    {
        if (width_bits >= 63U || frequency_hz == 0U)
        {
            return nanoseconds::max();
        }
        // fast_hz = hz + floor(hz * ppm / 1e6) + 1. Multiply before dividing so sub-MHz
        // oscillators (e.g. 32768 Hz RTC) still apply the declared ppm; the older
        // (hz/1e6)*ppm form dropped the whole term whenever hz < 1e6.
        uint64_t ppm_term = 0;
        if (frequency_tolerance_ppm != 0U)
        {
            if (frequency_hz > UINT64_MAX / frequency_tolerance_ppm)
            {
                ppm_term = (frequency_hz / 1'000'000U) * frequency_tolerance_ppm +
                           ((frequency_hz % 1'000'000U) * frequency_tolerance_ppm) / 1'000'000U;
            }
            else
            {
                ppm_term = (frequency_hz * frequency_tolerance_ppm) / 1'000'000U;
            }
        }
        // Reject unsigned overflow in frequency_hz + ppm_term + 1 before forming fast_hz.
        if (ppm_term > UINT64_MAX - 1U || frequency_hz > (UINT64_MAX - 1U) - ppm_term)
        {
            return nanoseconds::max();
        }
        const uint64_t fast_hz = frequency_hz + ppm_term + 1U;
        const auto ns = core::ticks_to_ns(mask(), fast_hz, rounding::down);
        // Zero / overflow / out-of-int64: no usable finite observation bound.
        if (!ns || ns.value() == 0U || ns.value() > static_cast<uint64_t>(INT64_MAX))
        {
            return nanoseconds::max();
        }
        return nanoseconds{static_cast<int64_t>(ns.value())};
    }
};

/// @brief Counter read interface implemented by platform adapters and the simulator.
///
/// @note read() must be callable concurrently from any context the integrator allows readers
///       in (threads, ISRs, other cores) and must not block.
class clocksource
{
public:
    /// @brief Return the current counter value, normalised to count up, masked to width_bits.
    [[nodiscard]] virtual uint64_t read() const noexcept = 0;

    /// @brief Static characteristics. Must remain constant unless frequency_may_change is set.
    [[nodiscard]] virtual const clocksource_info& info() const noexcept = 0;

protected:
    ~clocksource() = default;
};

} // namespace chronos::clocksource
