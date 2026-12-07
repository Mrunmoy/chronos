// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file observation.hpp
/// @brief The single currency between reference producers (NTP, PTP, GNSS/PPS, RTC, manual)
///        and consumers (reference selection, discipline).
///
/// An observation pairs a local monotonic instant with what a reference says the UTC (POSIX
/// realtime) time was at that instant, plus explicit error bounds. Producers never touch the
/// local clocks; they only report.

#pragma once

#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::sync
{

/// @brief Kind of reference that produced an observation.
enum class reference_kind : uint8_t
{
    rtc,
    ntp,
    sntp,
    ptp,
    gnss,
    pps,
    external_pulse,
    manual,
    persistent,
    virtual_reference,
    custom,
};

/// @brief Caller-assigned identifier of a reference instance (unique within one system).
using reference_id = uint16_t;

/// @brief Reachability/health reported by a reference producer.
enum class reference_status : uint8_t
{
    inactive,    ///< Not started or administratively disabled.
    unreachable, ///< No valid responses within the reachability window.
    reachable,   ///< Producing observations.
    denied,      ///< Server refused service (e.g. NTP Kiss-o'-Death DENY/RSTR).
    rate_limited,///< Server asked us to slow down (e.g. NTP RATE).
    invalid,     ///< Producing data that fails validation.
    unsynchronised, ///< Reference itself reports no synchronisation (e.g. NTP LI=3, stratum 16).
};

/// @brief Error bound meaning "unknown / unbounded" for time_observation::uncertainty and
///        time_observation::root_error.
///
/// It is the largest representable value, so it is absorbing under total_error() and any
/// consumer with a finite error limit rejects the observation. It equals the "unbounded" value
/// of chronos::clock_quality::max_error, so producers may pass either through unchanged.
inline constexpr nanoseconds k_unknown_error = nanoseconds::max();

/// @brief One time measurement against a reference.
struct time_observation
{
    reference_id source{0};
    reference_kind kind{reference_kind::custom};
    trust_level trust{trust_level::untrusted};

    /// Local disciplined-monotonic instant the measurement refers to.
    monotonic_time local{};
    /// Reference's UTC (POSIX, leap seconds not counted) time at @ref local.
    realtime_time reference{};

    /// Half-width bound on |reference - true UTC at local| from this measurement alone,
    /// including the path asymmetry bound (NTP: round-trip delay / 2; PTP: the configured
    /// asymmetry bound, by default the mean one-way path delay) and timestamp quantisation.
    /// This, not @ref delay, is what consumers weigh and bound samples by.
    nanoseconds uncertainty{0};
    /// Network delay measured for this sample, diagnostic only (0 when not applicable).
    /// Its meaning is protocol-specific and NOT comparable across reference kinds:
    /// * ntp / sntp: round-trip delay ((T4 - T1) - (T3 - T2), RFC 5905 section 8);
    /// * ptp: mean one-way path delay (meanPathDelay, E2E or P2P);
    /// * others: 0.
    /// Consumers must not derive error bounds from it (that is already in @ref uncertainty);
    /// discipline_engine only rejects a negative value as malformed.
    nanoseconds delay{0};
    /// Error of the reference relative to its own primary source (NTP root delay/2 +
    /// root dispersion, PTP grandmaster accuracy, ...); @ref k_unknown_error when unknown.
    nanoseconds root_error{0};

    uint8_t stratum{16};               ///< Distance from a primary reference (0..15; 16 unsync).
    leap_indicator leap{leap_indicator::unknown};
    bool tai_offset_valid{false};
    int16_t tai_offset_s{0};           ///< TAI - UTC announced by the reference when valid.
    /// True when the sample is estimated rather than directly measured against a primary
    /// event (e.g. PPS flywheel labelling, GNSS message-only without a pulse). Consumers may
    /// weight or refuse derived samples; discipline does not reject them by default.
    bool derived{false};

    /// @brief Total error bound (uncertainty + root_error), saturating.
    [[nodiscard]] constexpr nanoseconds total_error() const noexcept
    {
        const int64_t a = uncertainty.count();
        const int64_t b = root_error.count();
        return (a > INT64_MAX - b) ? nanoseconds::max() : nanoseconds{a + b};
    }
};

/// @brief Receiver of observations and reference status (implemented by selection/discipline).
///
/// @note Calls arrive from the producer's execution context; producers never call this from
///       interrupt context. Implementations must not call back into the producer.
class observation_sink
{
public:
    virtual void on_observation(const time_observation& obs) noexcept = 0;
    virtual void on_reference_status(reference_id source, reference_status status) noexcept = 0;

protected:
    ~observation_sink() = default;
};

} // namespace chronos::sync
