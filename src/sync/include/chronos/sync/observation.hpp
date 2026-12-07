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
    /// including path asymmetry bound (e.g. NTP delay/2) and timestamp quantisation.
    nanoseconds uncertainty{0};
    /// Round-trip / path delay measured for this sample (0 when not applicable).
    nanoseconds delay{0};
    /// Error of the reference relative to its own primary source (NTP root delay/2 +
    /// root dispersion, PTP grandmaster accuracy, ...).
    nanoseconds root_error{0};

    uint8_t stratum{16};               ///< Distance from a primary reference (0..15; 16 unsync).
    leap_indicator leap{leap_indicator::unknown};
    bool tai_offset_valid{false};
    int16_t tai_offset_s{0};           ///< TAI - UTC announced by the reference when valid.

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
