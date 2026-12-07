// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file instant.hpp
/// @brief Wide-range instants on the POSIX, UTC, TAI and GPS time scales, POSIX <-> civil
///        conversion, and the GPS-week and NTP-era rollover helpers.
///
/// Time scales (each instant type is a distinct type; mixing them does not compile):
/// * posix_instant: POSIX "seconds since the Epoch" (POSIX.1-2024 XBD 4.19). Every day has
///   exactly 86400 s, leap seconds are not counted and cannot be named. POSIX leaves years
///   before 1970 undefined; Chronos extends the formula proleptically, as std::chrono::sys_time
///   does.
/// * utc_instant: SI seconds since 1970-01-01T00:00:00 UTC *including* inserted leap seconds,
///   the same count as std::chrono::utc_clock ([time.clock.utc]). Needs a leap table.
/// * tai_instant: TAI seconds counted on TAI's own calendar from 1970-01-01T00:00:00 TAI, i.e.
///   posix + (TAI - UTC); the same epoch as chronos::tai_time and Linux CLOCK_TAI.
/// * gps_instant: seconds since 1980-01-06T00:00:00 UTC on the GPS scale, which never inserts
///   leap seconds and is TAI - 19 s ([time.clock.gps]; IS-GPS-200 was not consulted).
///
/// An instant is int64 seconds plus a normalised nanosecond field (0 <= ns < 1e9), so it covers
/// the full int64 seconds range, far beyond the +/-292 years of chronos::nanoseconds.

#pragma once

#include "chronos/calendar/civil.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>
#include <limits>

namespace chronos::calendar
{

// ── instants ────────────────────────────────────────────────────

struct posix_scale
{
};
struct utc_scale
{
};
struct tai_scale
{
};
struct gps_scale
{
};

/// @brief Seconds plus nanoseconds on time scale @p Scale. Invariant: 0 <= nanoseconds < 1e9;
///        a negative instant has a negative seconds field and a non-negative fraction.
template <typename Scale>
struct instant
{
    int64_t seconds{0};
    uint32_t nanoseconds{0};

    [[nodiscard]] constexpr bool operator==(const instant&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const instant&) const noexcept = default;
};

using posix_instant = instant<posix_scale>;
using utc_instant = instant<utc_scale>;
using tai_instant = instant<tai_scale>;
using gps_instant = instant<gps_scale>;

/// GPS epoch 1980-01-06T00:00:00 UTC as POSIX seconds.
inline constexpr int64_t k_gps_epoch_posix = 315'964'800;
/// TAI - GPS, fixed by definition.
inline constexpr int64_t k_tai_minus_gps = 19;
/// NTP prime epoch 1900-01-01 as POSIX seconds (negative).
inline constexpr int64_t k_ntp_epoch_posix = -2'208'988'800;
inline constexpr int64_t k_seconds_per_week = 604'800;

namespace detail
{
[[nodiscard]] constexpr bool add_overflows(int64_t a, int64_t b) noexcept
{
    return (b > 0) ? (a > std::numeric_limits<int64_t>::max() - b)
                   : (a < std::numeric_limits<int64_t>::min() - b);
}

[[nodiscard]] constexpr int64_t floor_div(int64_t a, int64_t b) noexcept
{
    const int64_t q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

[[nodiscard]] constexpr int64_t floor_mod(int64_t a, int64_t b) noexcept
{
    const int64_t r = a % b; // no multiplication: safe for INT64_MIN
    return (r != 0 && ((r < 0) != (b < 0))) ? r + b : r;
}
} // namespace detail

/// @brief Shift @p t by @p delta_s whole seconds into scale @p To (overflow-checked).
template <typename To, typename From>
[[nodiscard]] constexpr result<instant<To>> rebase(const instant<From>& t, int64_t delta_s) noexcept
{
    if (detail::add_overflows(t.seconds, delta_s))
    {
        return errc::overflow;
    }
    return instant<To>{t.seconds + delta_s, t.nanoseconds};
}

// ── core time point interop ─────────────────────────────────────

/// @return The instant as int64 nanoseconds, or errc::overflow beyond about +/-292 years.
template <typename Scale>
[[nodiscard]] constexpr result<nanoseconds> to_nanoseconds(const instant<Scale>& t) noexcept
{
    constexpr int64_t k_max_s = std::numeric_limits<int64_t>::max() / k_ns_per_s;
    if (t.nanoseconds >= k_ns_per_s)
    {
        return errc::invalid_argument;
    }
    // Negative instants are computed as (s + 1) s + (ns - 1 s) so INT64_MIN stays reachable.
    const int64_t whole = t.seconds >= 0 ? t.seconds : t.seconds + 1;
    const int64_t frac =
        t.seconds >= 0 ? int64_t{t.nanoseconds} : int64_t{t.nanoseconds} - k_ns_per_s;
    if (whole > k_max_s || whole < -k_max_s)
    {
        return errc::overflow;
    }
    const int64_t base = whole * k_ns_per_s;
    if (detail::add_overflows(base, frac))
    {
        return errc::overflow;
    }
    return nanoseconds{base + frac};
}

template <typename Scale>
[[nodiscard]] constexpr instant<Scale> from_nanoseconds(nanoseconds ns) noexcept
{
    const int64_t s = detail::floor_div(ns.count(), k_ns_per_s);
    return instant<Scale>{s, static_cast<uint32_t>(ns.count() - s * k_ns_per_s)};
}

[[nodiscard]] constexpr result<realtime_time> to_realtime(const posix_instant& t) noexcept
{
    const result<nanoseconds> ns = to_nanoseconds(t);
    if (!ns)
    {
        return ns.error();
    }
    return realtime_time{ns.value()};
}

[[nodiscard]] constexpr posix_instant from_realtime(realtime_time t) noexcept
{
    return from_nanoseconds<posix_scale>(t.time_since_epoch());
}

/// @brief Chronos core TAI domain (TAI since 1970-01-01 00:00:00 TAI) from a tai_instant.
[[nodiscard]] constexpr result<chronos::tai_time> to_core_tai(const tai_instant& t) noexcept
{
    const result<nanoseconds> ns = to_nanoseconds(t);
    if (!ns)
    {
        return ns.error();
    }
    return chronos::tai_time{ns.value()};
}

[[nodiscard]] constexpr tai_instant from_core_tai(chronos::tai_time t) noexcept
{
    return from_nanoseconds<tai_scale>(t.time_since_epoch());
}

// ── POSIX <-> civil ─────────────────────────────────────────────

/// Largest |UTC offset| accepted by the offset-aware conversions (just under 24 h).
inline constexpr int32_t k_max_offset_s = 24 * 3600 - 1;

/// @brief POSIX instant of local civil time @p t observed at UTC offset @p offset_s
///        (local = UTC + offset).
/// @return errc::invalid_argument for invalid fields or second == 60 (POSIX cannot name a
///         leap second; use the leap-table functions), errc::overflow beyond int64 seconds.
[[nodiscard]] constexpr result<posix_instant> to_posix(const civil_time& t,
                                                       int32_t offset_s = 0) noexcept
{
    if (!is_valid(t, false) || offset_s > k_max_offset_s || offset_s < -k_max_offset_s)
    {
        return errc::invalid_argument;
    }
    const int64_t days = days_from_civil_unchecked(t.date());
    int64_t tod = t.hour * 3600 + t.minute * 60 + t.second - offset_s;
    // Negative days are computed as (days + 1) d + (tod - 1 d) so INT64_MIN stays reachable.
    const int64_t whole = days >= 0 ? days : days + 1;
    tod = days >= 0 ? tod : tod - k_seconds_per_day;
    constexpr int64_t k_limit = std::numeric_limits<int64_t>::max() / k_seconds_per_day;
    if (whole > k_limit || whole < -k_limit)
    {
        return errc::overflow;
    }
    const int64_t base = whole * k_seconds_per_day;
    if (detail::add_overflows(base, tod))
    {
        return errc::overflow;
    }
    return posix_instant{base + tod, t.nanosecond};
}

/// @brief Local civil time of POSIX instant @p t at UTC offset @p offset_s. Never yields
///        second == 60.
/// @return errc::invalid_argument for an out-of-range offset, errc::out_of_range if the local
///         date leaves the supported year range (only near int64 limits).
[[nodiscard]] constexpr result<civil_time> to_civil(const posix_instant& t,
                                                    int32_t offset_s = 0) noexcept
{
    if (offset_s > k_max_offset_s || offset_s < -k_max_offset_s || t.nanoseconds >= k_ns_per_s)
    {
        return errc::invalid_argument;
    }
    const int64_t days = detail::floor_div(t.seconds, k_seconds_per_day);
    int64_t tod = detail::floor_mod(t.seconds, k_seconds_per_day) + offset_s;
    int64_t day_adj = 0;
    if (tod < 0)
    {
        tod += k_seconds_per_day;
        day_adj = -1;
    }
    else if (tod >= k_seconds_per_day)
    {
        tod -= k_seconds_per_day;
        day_adj = 1;
    }
    const result<civil_date> d = from_days(days + day_adj);
    if (!d)
    {
        return d.error();
    }
    return civil_time{d.value().year,
                      d.value().month,
                      d.value().day,
                      static_cast<uint8_t>(tod / 3600),
                      static_cast<uint8_t>((tod / 60) % 60),
                      static_cast<uint8_t>(tod % 60),
                      t.nanoseconds};
}

// ── GPS ─────────────────────────────────────────────────────────

/// @brief GPS from TAI: a fixed offset, independent of leap seconds.
[[nodiscard]] constexpr result<gps_instant> to_gps(const tai_instant& t) noexcept
{
    return rebase<gps_scale>(t, -(k_gps_epoch_posix + k_tai_minus_gps));
}

[[nodiscard]] constexpr result<tai_instant> to_tai(const gps_instant& t) noexcept
{
    return rebase<tai_scale>(t, k_gps_epoch_posix + k_tai_minus_gps);
}

/// @brief GPS week number (full, not truncated) and time of week.
struct gps_week_time
{
    int64_t week{0};
    uint32_t seconds_of_week{0}; ///< 0..604799
    uint32_t nanoseconds{0};

    [[nodiscard]] constexpr bool operator==(const gps_week_time&) const noexcept = default;
};

[[nodiscard]] constexpr gps_week_time to_week_time(const gps_instant& t) noexcept
{
    const int64_t w = detail::floor_div(t.seconds, k_seconds_per_week);
    return gps_week_time{w, static_cast<uint32_t>(t.seconds - w * k_seconds_per_week),
                         t.nanoseconds};
}

[[nodiscard]] constexpr result<gps_instant> from_week_time(const gps_week_time& w) noexcept
{
    constexpr int64_t k_limit = std::numeric_limits<int64_t>::max() / k_seconds_per_week - 1;
    if (w.seconds_of_week >= k_seconds_per_week || w.nanoseconds >= k_ns_per_s ||
        w.week > k_limit || w.week < -k_limit)
    {
        return errc::invalid_argument;
    }
    return gps_instant{w.week * k_seconds_per_week + w.seconds_of_week, w.nanoseconds};
}

/// @brief Resolve a truncated GPS week number (e.g. the 10-bit legacy or 13-bit CNAV field).
///
/// Picks the full week congruent to @p truncated modulo 2^@p bits that is nearest to
/// @p reference_week (ties resolve forward). The reference must be within half a rollover
/// period (512 weeks, about 9.8 years, for 10 bits) of the true week: a stale reference (for
/// example a firmware build date older than that) silently yields the wrong era.
/// @return errc::invalid_argument when @p bits is not in 1..30 or @p truncated does not fit.
[[nodiscard]] constexpr result<int64_t> resolve_gps_week(uint32_t truncated, unsigned bits,
                                                         int64_t reference_week) noexcept
{
    if (bits < 1U || bits > 30U || truncated >= (uint32_t{1} << bits) || reference_week < 0 ||
        reference_week > (int64_t{1} << 40))
    {
        return errc::invalid_argument;
    }
    const int64_t period = int64_t{1} << bits;
    const int64_t base = reference_week - period / 2;
    return base + detail::floor_mod(static_cast<int64_t>(truncated) - base, period);
}

// ── NTP eras ────────────────────────────────────────────────────

/// @brief NTP (RFC 5905) era and 32-bit era offset of a POSIX second.
struct ntp_era_seconds
{
    int32_t era{0};      ///< Era 0 began 1900-01-01; era 1 begins 2036-02-07T06:28:16Z.
    uint32_t seconds{0}; ///< Seconds within the era (the on-wire 32-bit field).

    [[nodiscard]] constexpr bool operator==(const ntp_era_seconds&) const noexcept = default;
};

[[nodiscard]] constexpr result<ntp_era_seconds> to_ntp(int64_t posix_seconds) noexcept
{
    if (detail::add_overflows(posix_seconds, -k_ntp_epoch_posix))
    {
        return errc::overflow;
    }
    const int64_t s = posix_seconds - k_ntp_epoch_posix;
    const int64_t era = detail::floor_div(s, int64_t{1} << 32);
    if (era > std::numeric_limits<int32_t>::max() || era < std::numeric_limits<int32_t>::min())
    {
        return errc::overflow;
    }
    return ntp_era_seconds{static_cast<int32_t>(era), static_cast<uint32_t>(s - (era << 32))};
}

[[nodiscard]] constexpr int64_t from_ntp(const ntp_era_seconds& t) noexcept
{
    return (static_cast<int64_t>(t.era) << 32) + static_cast<int64_t>(t.seconds) +
           k_ntp_epoch_posix;
}

/// @brief POSIX seconds of an on-wire 32-bit NTP seconds field, choosing the era that puts the
///        result within [pivot - 2^31, pivot + 2^31) seconds of @p pivot_posix (RFC 5905
///        section 6 era disambiguation). The pivot must be within about 68 years of the truth.
/// @return errc::out_of_range when |pivot| exceeds 2^60 s.
[[nodiscard]] constexpr result<int64_t> resolve_ntp_seconds(uint32_t wire_seconds,
                                                            int64_t pivot_posix) noexcept
{
    if (pivot_posix > (int64_t{1} << 60) || pivot_posix < -(int64_t{1} << 60))
    {
        return errc::out_of_range;
    }
    const int64_t base = pivot_posix - k_ntp_epoch_posix - (int64_t{1} << 31);
    const int64_t s =
        base + detail::floor_mod(static_cast<int64_t>(wire_seconds) - base, int64_t{1} << 32);
    return s + k_ntp_epoch_posix;
}

} // namespace chronos::calendar
