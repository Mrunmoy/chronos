// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file clock_control.hpp
/// @brief What the discipline needs from a steerable clock, and the timekeeper adapter.
///
/// The discipline never reaches into a timekeeper directly: it reads and steers the clock
/// through this interface, so it can drive any clock (a timekeeper, a simulated clock, a
/// hardware PHC) and be tested against fakes.
///
/// Required semantics of an implementation:
/// * monotonic_now() never decreases and is never stepped; set_frequency() changes only its
///   rate, continuously (no phase jump).
/// * realtime = monotonic + offset; step_realtime() moves only that offset.
/// * set_frequency() is a rate relative to nominal; the clock may refuse values beyond
///   max_frequency().

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::timekeeping
{
class timekeeper;
} // namespace chronos::timekeeping

namespace chronos::discipline
{

class clock_control
{
public:
    // ── readers ─────────────────────────────────────────────────

    /// @brief Disciplined monotonic time; never decreases.
    [[nodiscard]] virtual monotonic_time monotonic_now() const noexcept = 0;

    /// @brief Map a monotonic instant onto the current realtime timeline (current offset).
    [[nodiscard]] virtual realtime_time to_realtime(monotonic_time t) const noexcept = 0;

    /// @brief Rate correction currently applied.
    [[nodiscard]] virtual frequency_offset frequency() const noexcept = 0;

    /// @brief Largest |frequency| the clock accepts.
    [[nodiscard]] virtual frequency_offset max_frequency() const noexcept = 0;

    [[nodiscard]] virtual clock_quality quality() const noexcept = 0;

    // ── writers ─────────────────────────────────────────────────

    /// @return errc::out_of_range beyond max_frequency().
    [[nodiscard]] virtual errc set_frequency(frequency_offset f) noexcept = 0;

    /// @brief Step realtime by @p delta; monotonic is unaffected.
    /// @return errc::rejected when the clock's own step policy refuses the step.
    [[nodiscard]] virtual errc step_realtime(nanoseconds delta) noexcept = 0;

    /// @brief Record TAI - UTC announced by a trusted reference.
    [[nodiscard]] virtual errc set_tai_offset(int16_t tai_minus_utc_s) noexcept = 0;

    /// @brief Publish the realtime quality record (state, trust, leap, error bounds).
    virtual void set_quality(const clock_quality& q) noexcept = 0;

protected:
    ~clock_control() = default;
};

/// @brief clock_control over a timekeeping::timekeeper.
///
/// @note The timekeeper's own step_policy still applies to step_realtime(); the discipline
///       treats a refusal as "slew instead".
class timekeeper_clock final : public clock_control
{
public:
    /// @param tk Must outlive the adapter and be initialised before use.
    explicit timekeeper_clock(timekeeping::timekeeper& tk) noexcept
        : m_tk(tk)
    {
    }

    [[nodiscard]] monotonic_time monotonic_now() const noexcept override;
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override;
    [[nodiscard]] frequency_offset frequency() const noexcept override;
    [[nodiscard]] frequency_offset max_frequency() const noexcept override;
    [[nodiscard]] clock_quality quality() const noexcept override;
    [[nodiscard]] errc set_frequency(frequency_offset f) noexcept override;
    [[nodiscard]] errc step_realtime(nanoseconds delta) noexcept override;
    [[nodiscard]] errc set_tai_offset(int16_t tai_minus_utc_s) noexcept override;
    void set_quality(const clock_quality& q) noexcept override;

private:
    timekeeping::timekeeper& m_tk;
};

} // namespace chronos::discipline
