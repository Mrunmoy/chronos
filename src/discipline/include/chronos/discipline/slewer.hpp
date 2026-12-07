// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file slewer.hpp
/// @brief Realtime phase correction by temporary, rate-limited frequency offset.
///
/// Behaviour follows the adjtime() model (BSD/Linux: a pending phase is removed by running the
/// clock fast or slow at a bounded rate, then the rate returns to the base frequency);
/// independently implemented. The clock is driven at base + slew, where slew is constant from
/// one set_pending() to the moment the pending phase is used up (or the next set_pending()):
///
/// * proportional mode: slew = pending / tau (the loop's proportional term);
/// * maximal mode: slew = +/- max_slew (adjtime-style bulk correction);
///
/// both clamped to +/- max_slew and so that base + slew stays within the clock's limit.
/// Because the rate is piecewise constant, the phase applied by slewing is known exactly as a
/// function of monotonic time, which lets the discipline translate measurements taken at an
/// earlier instant into the current correction frame.
///
/// The applied phase is accounted in disciplined-monotonic time, which itself runs at
/// (1 + total frequency) against true time: the accounted phase is off by a relative
/// |base + slew| (at most 5e-4 of the slewed amount with a 500 ppm clock). Inside the
/// discipline loop that residue is simply measured and corrected by the next sample.
///
/// settle() must be called at (or soon after) next_event(); a late call lets the slew run past
/// zero by slew * lateness, which is accounted for (the pending value then changes sign and is
/// removed by the next correction).

#pragma once

#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::discipline
{

struct slewer_config
{
    uint32_t time_constant_s{32};                                    ///< Proportional tau.
    frequency_offset max_slew{frequency_offset::from_ppb(500'000)};  ///< |slew| limit.
    frequency_offset clock_max{frequency_offset::from_ppb(500'000)}; ///< |base + slew| limit.
};

class slewer
{
public:
    /// @brief Largest |pending| accepted (about 19.5 h).
    static constexpr int64_t k_max_pending_ns = int64_t{1} << 46;

    explicit slewer(const slewer_config& cfg = {}) noexcept
        : m_cfg(cfg)
    {
    }

    /// @brief Drop any pending phase and start at @p base at time @p now.
    void reset(nanoseconds now, frequency_offset base) noexcept;

    /// @brief Change the base (oscillator correction) frequency at @p now; the slew request
    ///        is kept and re-limited against the clock's range.
    void set_base(nanoseconds now, frequency_offset base) noexcept;

    /// @brief Replace the pending phase with @p phase at @p now.
    /// @param at_max_rate Slew at max_slew instead of phase / tau.
    void set_pending(nanoseconds now, nanoseconds phase, bool at_max_rate = false) noexcept;

    /// @brief Account for elapsed time; ends the slew when the pending phase is used up.
    void settle(nanoseconds now) noexcept;

    /// @brief Frequency to program into the clock (base + effective slew).
    [[nodiscard]] frequency_offset output() const noexcept
    {
        return frequency_offset{m_base + m_rate};
    }
    [[nodiscard]] frequency_offset base() const noexcept
    {
        return frequency_offset{m_base};
    }
    [[nodiscard]] frequency_offset slew_rate() const noexcept
    {
        return frequency_offset{m_rate};
    }
    /// @brief Phase still to be removed at @p t (t >= the last segment start).
    [[nodiscard]] nanoseconds pending_at(nanoseconds t) const noexcept;
    /// @brief Total phase applied by slewing up to @p t (exact back to the previous rate
    ///        change, extrapolated before that).
    [[nodiscard]] nanoseconds applied_at(nanoseconds t) const noexcept;
    /// @brief Instant at which settle() should next run (nanoseconds::max() when idle).
    [[nodiscard]] nanoseconds next_event() const noexcept
    {
        return nanoseconds{m_stop};
    }
    /// @brief True if the slew was rate-limited since the last call; clears the flag.
    [[nodiscard]] bool take_saturated() noexcept;
    [[nodiscard]] bool saturated() const noexcept
    {
        return m_saturated;
    }

private:
    [[nodiscard]] int64_t pending_sub_at(int64_t t) const noexcept;
    [[nodiscard]] int64_t applied_sub_at(int64_t t) const noexcept;
    void begin_segment(int64_t now, int64_t pending_sub) noexcept;
    void apply_limits() noexcept;

    slewer_config m_cfg;
    int64_t m_base{0};
    int64_t m_requested{0}; ///< Slew asked for (after max_slew), before the clock limit.
    int64_t m_rate{0};      ///< Effective slew in the current segment.
    // Current segment: starts at m_start with m_pending/m_applied (units: ns << 16).
    int64_t m_start{0};
    int64_t m_pending{0};
    int64_t m_applied{0};
    int64_t m_stop{INT64_MAX};
    // Previous segment, for instants before m_start.
    int64_t m_prev_start{0};
    int64_t m_prev_applied{0};
    int64_t m_prev_rate{0};
    bool m_saturated{false};
};

} // namespace chronos::discipline
