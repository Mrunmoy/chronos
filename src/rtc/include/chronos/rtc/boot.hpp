// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file boot.hpp
/// @brief Boot-time realtime estimate from an RTC and/or persisted state (network-sync
///        lifecycle steps 2-3: realtime from RTC/persistent storage, UTC unsynchronised).
///
/// The estimate is always sync_state::unsynchronised with trust_level::untrusted: an RTC or a
/// stored timestamp is never a trusted reference by itself. Its uncertainty is
///
///   resolution/2 + read window/2 + error when the RTC was last set
///   + drift bound x time since the RTC was last set
///
/// where the drift bound is the calibrated RTC frequency uncertainty when a calibration is
/// stored (and the reading is corrected by the calibrated frequency), else the device's
/// rtc_info::drift_bound_ppb. If the RTC was never set from a known-good time the uncertainty
/// is unbounded (nanoseconds::max()). After boot, realtime runs on the monotonic clock; the
/// growth of its error from then on is the discipline's business, not this helper's.

#pragma once

#include "chronos/calendar/instant.hpp"
#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"
#include "chronos/rtc/persistent_state.hpp"
#include "chronos/rtc/rtc_device.hpp"

#include <concepts>
#include <cstdint>
#include <limits>

namespace chronos::rtc
{

struct boot_config
{
    /// RTC readings before this are implausible (e.g. the firmware build time).
    calendar::posix_instant earliest_plausible{0, 0};
    /// RTC readings after this are implausible.
    calendar::posix_instant latest_plausible{std::numeric_limits<int64_t>::max(), 0};
    /// Accept an RTC reading this far before last-known-good (minus its uncertainty) before
    /// declaring the RTC wrong (it lost time or was reset).
    nanoseconds backward_tolerance{std::chrono::seconds{2}};
    /// Fall back to last-known-good (as a lower bound, unbounded uncertainty) when the RTC is
    /// unusable.
    bool use_last_known_good_fallback{true};
};

enum class boot_source : uint8_t
{
    rtc,
    last_known_good,
};

/// @brief Realtime estimate valid at monotonic instant @ref at.
struct boot_estimate
{
    boot_source source{boot_source::rtc};
    realtime_time time{};
    monotonic_time at{};
    nanoseconds uncertainty{nanoseconds::max()}; ///< Half-width; max() means unbounded.
    clock_quality quality{};                     ///< unsynchronised, untrusted.
    errc rtc_error{errc::ok}; ///< Why the RTC was not used (ok when source == rtc).
};

/// @brief Read the RTC (bracketed by two monotonic reads) and build a realtime estimate.
///
/// @param device RTC; read once.
/// @param clocks Local clocks; only monotonic_now() is used.
/// @param state Persisted state from persistent_store::load(), or nullptr if none.
/// @return The estimate; or, when neither the RTC nor last-known-good is usable, the reason
///         the RTC was rejected: a device error, errc::invalid_state (time invalid or
///         oscillator stopped), errc::rejected (implausible reading), or errc::out_of_range.
/// Context: thread context (blocks for the RTC read).
[[nodiscard]] result<boot_estimate> estimate_boot_time(rtc_device& device,
                                                       const core::clock_reader& clocks,
                                                       const persistent_state* state,
                                                       const boot_config& config = {}) noexcept;

/// @brief A clock that can take a boot estimate (chronos::timekeeping::timekeeper qualifies).
template <typename Clock>
concept realtime_initialisable = requires(Clock& c, realtime_time t, const clock_quality& q) {
    { c.monotonic_now() } -> std::same_as<monotonic_time>;
    { c.set_realtime(t) } -> std::same_as<errc>;
    c.set_quality(q);
};

/// @brief Set @p clock's realtime from @p estimate, advanced by the monotonic time elapsed
///        since the estimate was taken, and publish its (unsynchronised) quality.
/// @return set_realtime()'s error, or errc::overflow.
template <realtime_initialisable Clock>
[[nodiscard]] errc apply_boot_estimate(Clock& clock, const boot_estimate& estimate) noexcept
{
    const nanoseconds elapsed = clock.monotonic_now() - estimate.at;
    if (elapsed.count() < 0 ||
        estimate.time.time_since_epoch().count() > nanoseconds::max().count() - elapsed.count())
    {
        return errc::overflow;
    }
    const errc e = clock.set_realtime(estimate.time + elapsed);
    if (e == errc::ok)
    {
        clock.set_quality(estimate.quality);
    }
    return e;
}

} // namespace chronos::rtc
