// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file gps_time.hpp
/// @brief GPS week / time-of-week <-> UTC (POSIX) conversion and week-number rollover handling.
///
/// Sources (IS-GPS-200 could not be fetched automatically; nothing here is verified against
/// it):
/// - GPS epoch 1980-01-06T00:00:00, time = weeks + seconds-of-week, not leap-second corrected,
///   10-bit week number rolling over every 1024 weeks (1999-08, 2019-04, 2038-11): gpsd
///   www/NMEA.adoc "Dates and times" (gpsd.io/NMEA.html, last updated 2026-12-06, gpsd commit
///   9d47b43822a3).
/// - TAI - GPS = 19 s: GPS time equalled UTC at its epoch, when TAI - UTC was 19 s
///   (IERS leap-seconds.list, spec-cache copy).
///
/// The GPS - UTC leap offset is never assumed: the caller (or receiver) supplies it. Rollover
/// resolution needs a caller-provided pivot because a truncated week number is ambiguous.

#pragma once

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"
#include "chronos/core/detail/civil.hpp"

#include <cstdint>

namespace chronos::gnss
{

/// POSIX seconds of the GPS epoch, 1980-01-06T00:00:00 UTC.
inline constexpr int64_t k_gps_epoch_unix_s = 315'964'800;
inline constexpr int64_t k_seconds_per_week = 604'800;
inline constexpr int64_t k_ns_per_week = k_seconds_per_week * 1'000'000'000;
/// TAI - GPS time, constant by construction.
inline constexpr int16_t k_tai_minus_gps_s = 19;

/// @brief GPS time with a full (un-truncated) week number.
struct gps_time
{
    uint32_t week{0};  ///< Full weeks since the GPS epoch.
    int64_t tow_ns{0}; ///< Time of week, [0, 604800 s).

    [[nodiscard]] constexpr bool operator==(const gps_time&) const noexcept = default;
};

/// @brief How a truncated week number is placed relative to the pivot week.
enum class week_window : uint8_t
{
    /// Result is the first matching week at or after the pivot (pivot = earliest possible
    /// date, e.g. firmware build date). Valid for 2^bits weeks after the pivot.
    forward_from_pivot,
    /// Result is the matching week closest to the pivot (pivot must be within 2^(bits-1)
    /// weeks of the true date). Ties resolve to the later week.
    nearest_to_pivot,
};

/// @brief Full GPS week containing the given POSIX instant (GPS - UTC ignored: the pivot is
///        coarse by nature). Instants before the GPS epoch map to week 0.
[[nodiscard]] constexpr uint32_t gps_week_of(realtime_time t) noexcept
{
    const int64_t s = core::detail::floor_div(t.time_since_epoch().count(), 1'000'000'000);
    if (s <= k_gps_epoch_unix_s)
    {
        return 0U;
    }
    const int64_t w = (s - k_gps_epoch_unix_s) / k_seconds_per_week;
    return (w > int64_t{UINT32_MAX}) ? UINT32_MAX : static_cast<uint32_t>(w);
}

/// @brief Full GPS week of a civil UTC date (convenience for pivot dates).
/// @return errc::invalid_argument for an invalid date.
[[nodiscard]] constexpr result<uint32_t> gps_week_of_date(int32_t year, uint32_t month,
                                                          uint32_t day) noexcept
{
    if (year < 1 || year > 1'000'000 || !core::detail::is_valid_date(year, month, day))
    {
        return errc::invalid_argument;
    }
    const int64_t s = core::detail::days_from_civil(year, month, day) * core::detail::k_seconds_per_day;
    return gps_week_of(realtime_time{nanoseconds{s * 1'000'000'000}});
}

/// @brief Resolve a truncated week number (e.g. 10-bit legacy or 13-bit CNAV) to a full week.
/// @param truncated Week number modulo 2^width_bits.
/// @param width_bits 1..20.
/// @param pivot_week Full week of the caller's pivot date.
/// @return errc::invalid_argument when @p width_bits is out of range or @p truncated does not
///         fit; errc::out_of_range when the result would not fit 32 bits.
[[nodiscard]] constexpr result<uint32_t> resolve_week(uint32_t truncated, uint32_t width_bits,
                                                      uint32_t pivot_week,
                                                      week_window window) noexcept
{
    if (width_bits < 1U || width_bits > 20U)
    {
        return errc::invalid_argument;
    }
    const int64_t modulus = int64_t{1} << width_bits;
    if (int64_t{truncated} >= modulus)
    {
        return errc::invalid_argument;
    }
    const int64_t pivot = pivot_week;
    int64_t base = pivot - (pivot % modulus) + int64_t{truncated};
    if (window == week_window::forward_from_pivot)
    {
        if (base < pivot)
        {
            base += modulus;
        }
    }
    else
    {
        // Candidates base - m, base, base + m: pick the one nearest the pivot, ties later.
        if (base - pivot > modulus / 2)
        {
            base -= modulus;
        }
        else if (pivot - base >= modulus / 2)
        {
            base += modulus;
        }
        if (base < 0)
        {
            base += modulus;
        }
    }
    if (base > int64_t{UINT32_MAX})
    {
        return errc::out_of_range;
    }
    return static_cast<uint32_t>(base);
}

/// @brief GPS time -> POSIX UTC.
/// @param gps_minus_utc_s Leap offset GPS - UTC in whole seconds valid at that instant (18 s
///        from 2017-01-01). Around a leap second the caller must pass the value in force at
///        the converted instant; the POSIX result cannot represent the inserted second.
/// @return errc::out_of_range for a time-of-week outside [0, 1 week); errc::overflow when the
///         result does not fit int64 nanoseconds.
[[nodiscard]] constexpr result<realtime_time> gps_to_utc(gps_time g,
                                                         int16_t gps_minus_utc_s) noexcept
{
    if (g.tow_ns < 0 || g.tow_ns >= k_ns_per_week)
    {
        return errc::out_of_range;
    }
    const int64_t secs = k_gps_epoch_unix_s - int64_t{gps_minus_utc_s};
    int64_t week_ns = 0;
    int64_t total = 0;
    if (core::mul_overflows(int64_t{g.week}, k_ns_per_week, week_ns) ||
        core::add_overflows(week_ns, g.tow_ns, total) ||
        core::add_overflows(total, secs * 1'000'000'000, total))
    {
        return errc::overflow;
    }
    return realtime_time{nanoseconds{total}};
}

/// @brief POSIX UTC -> GPS time (inverse of gps_to_utc for the same leap offset).
/// @return errc::out_of_range for instants before the GPS epoch.
[[nodiscard]] constexpr result<gps_time> utc_to_gps(realtime_time t,
                                                    int16_t gps_minus_utc_s) noexcept
{
    int64_t since = 0;
    const int64_t offset_ns =
        (k_gps_epoch_unix_s - int64_t{gps_minus_utc_s}) * 1'000'000'000;
    if (core::sub_overflows(t.time_since_epoch().count(), offset_ns, since) || since < 0)
    {
        return errc::out_of_range;
    }
    const int64_t week = since / k_ns_per_week;
    if (week > int64_t{UINT32_MAX})
    {
        return errc::out_of_range;
    }
    return gps_time{static_cast<uint32_t>(week), since % k_ns_per_week};
}

} // namespace chronos::gnss
