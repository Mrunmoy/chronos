// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file nmea_time.hpp
/// @brief Turns an NMEA byte stream into @ref time_message labels for the pulse matcher.
///
/// Field semantics follow gpsd's documentation (gpsd.io/NMEA.html, last updated 2026-12-06,
/// gpsd commit 9d47b43822a3), not the NMEA 0183 text:
/// - RMC status 'A' valid / 'V' warning; when the FAA mode field is present it dominates the
///   status ("A"/"D" valid, others not; gpsd citing [NTUM] and [IEC61162-1]). Chronos also
///   accepts the RTK/precise modes F, R and P as valid and treats E (dead reckoning), M
///   (manual), S (simulator), N, C and U as invalid for timing.
/// - GGA quality 0 = no fix; 1..5 (GPS, DGPS, PPS, RTK, float RTK) valid; 6 (estimated),
///   7 (manual), 8 (simulation) invalid for timing.
/// - GSA fix mode 1 = no fix.
/// - RMC carries a two-digit year; gpsd maps 69..99 to 19xx. Chronos instead uses a
///   caller-supplied pivot year (window [pivot, pivot + 99]).
/// Labels outside the POSIX nanosecond range of realtime_time (before 1970 or after
/// 2262-04-11) are rejected.
/// NMEA sentences carry no leap-second announcement and no GPS - UTC offset, so messages
/// from this source have leap = unknown and gps_utc_valid = false.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"
#include "chronos/gnss/nmea.hpp"
#include "chronos/gnss/time_message.hpp"

#include <cstdint>

namespace chronos::gnss
{

struct nmea_time_config
{
    /// Sentence whose timestamp labels the epoch (the other sentences only supply validity).
    nmea::sentence_type carrier{nmea::sentence_type::rmc};
    /// RMC two-digit years map to [pivot, pivot + 99].
    uint16_t century_pivot_year{1980};
    /// Labels must be within this distance of a whole second; others (e.g. 5 Hz
    /// intermediate epochs) produce no message. A label just below a whole second rounds up.
    nanoseconds max_fraction{1'000'000};
    /// GGA/GSA/RMC status older than this (local time) is not correlated with a ZDA label.
    nanoseconds status_max_age{1'500'000'000};
};

/// @brief Stateful NMEA -> time_message converter with an internal @ref nmea::framer.
///
/// Context: single producer; not reentrant; never allocates.
class nmea_time_source
{
public:
    struct counters
    {
        uint32_t sentences{0};
        uint32_t malformed{0};
        uint32_t checksum_errors{0};
        uint32_t unsupported{0};
        uint32_t rejected_labels{0}; ///< Time fields inconsistent or misaligned.
        uint32_t messages{0};
    };

    explicit nmea_time_source(const nmea_time_config& config = {}) noexcept
        : m_config(config)
    {
    }

    /// @brief Feed one received byte.
    /// @return A message when this byte completed a carrier sentence that yields a label;
    ///         errc::unavailable otherwise (including framing and parse errors, which are
    ///         counted in stats()).
    [[nodiscard]] result<time_message> push(char c, monotonic_time received) noexcept;

    /// @brief Feed one already-parsed sentence received at @p received.
    /// @return A message, errc::unavailable when the sentence yields none, or errc::rejected
    ///         when its time fields cannot be a valid label.
    [[nodiscard]] result<time_message> on_sentence(const nmea::sentence& s,
                                                   monotonic_time received) noexcept;

    [[nodiscard]] const counters& stats() const noexcept
    {
        return m_counters;
    }

    [[nodiscard]] const nmea::framer& framing() const noexcept
    {
        return m_framer;
    }

private:
    struct status_record
    {
        bool present{false};
        fix_validity validity{fix_validity::unknown};
        uint32_t second_of_day{0};
        monotonic_time received{};
    };

    [[nodiscard]] result<time_message> make(int64_t year, uint32_t month, uint32_t day,
                                            const nmea::time_of_day& t, fix_validity v,
                                            message_origin origin,
                                            monotonic_time received) noexcept;
    [[nodiscard]] fix_validity correlated(uint32_t second_of_day,
                                          monotonic_time received) const noexcept;
    [[nodiscard]] fix_validity gsa_veto(fix_validity v, monotonic_time received) const noexcept;

    nmea_time_config m_config;
    nmea::framer m_framer{};
    status_record m_status{};
    status_record m_gsa{};
    counters m_counters{};
};

} // namespace chronos::gnss
