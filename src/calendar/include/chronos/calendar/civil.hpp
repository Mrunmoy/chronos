// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file civil.hpp
/// @brief Proleptic Gregorian civil dates and broken-down times over a wide year range.
///
/// Day numbers count days since 1970-01-01 (the POSIX epoch), the same as
/// std::chrono::sys_days. The day/date algorithms are the public-domain ones described by
/// H. Hinnant ("chrono-Compatible Low-Level Date Algorithms"), widened to int64 years.
///
/// std::chrono::year_month_day is not used as the primary type because its year is limited to
/// [-32767, 32767]; to_std()/from_std() convert where it fits. All functions are constexpr,
/// allocation-free and callable from any context.

#pragma once

#include "chronos/core/error.hpp"

#include <chrono>
#include <cstdint>

namespace chronos::calendar
{

// ── constants ───────────────────────────────────────────────────

inline constexpr int64_t k_seconds_per_day = 86'400;
inline constexpr int64_t k_ns_per_s = 1'000'000'000;

/// Years accepted by the date functions. Every day number in this range fits int64 with
/// headroom; conversions to seconds check separately for int64 overflow.
inline constexpr int64_t k_min_year = -1'000'000'000'000;
inline constexpr int64_t k_max_year = 1'000'000'000'000;

// ── types ───────────────────────────────────────────────────────

/// @brief Proleptic Gregorian calendar date. Year 0 exists (= 1 BCE), as in ISO 8601.
struct civil_date
{
    int64_t year{1970};
    uint8_t month{1}; ///< 1..12
    uint8_t day{1};   ///< 1..days_in_month

    [[nodiscard]] constexpr bool operator==(const civil_date&) const noexcept = default;
};

/// @brief Broken-down time of day with nanoseconds. second may be 60 only to name a UTC
///        positive leap second; functions that cannot represent it say so.
struct civil_time
{
    int64_t year{1970};
    uint8_t month{1};
    uint8_t day{1};
    uint8_t hour{0};   ///< 0..23
    uint8_t minute{0}; ///< 0..59
    uint8_t second{0}; ///< 0..59, or 60 for a leap second
    uint32_t nanosecond{0};

    [[nodiscard]] constexpr civil_date date() const noexcept
    {
        return civil_date{year, month, day};
    }

    [[nodiscard]] constexpr bool operator==(const civil_time&) const noexcept = default;
};

/// @brief ISO 8601 week date: week-numbering year, week 1..53, weekday 1 (Monday)..7 (Sunday).
struct iso_week_date
{
    int64_t year{1970};
    uint8_t week{1};
    uint8_t weekday{4};

    [[nodiscard]] constexpr bool operator==(const iso_week_date&) const noexcept = default;
};

// ── predicates ──────────────────────────────────────────────────

[[nodiscard]] constexpr bool is_leap_year(int64_t y) noexcept
{
    return (y % 4 == 0) && ((y % 100 != 0) || (y % 400 == 0));
}

/// @return Days in month @p m (1..12) of year @p y; 0 for an invalid month.
[[nodiscard]] constexpr uint8_t days_in_month(int64_t y, unsigned m) noexcept
{
    constexpr uint8_t k_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1U || m > 12U)
    {
        return 0;
    }
    return (m == 2U && is_leap_year(y)) ? uint8_t{29} : k_days[m - 1U];
}

[[nodiscard]] constexpr bool is_valid(const civil_date& d) noexcept
{
    return d.year >= k_min_year && d.year <= k_max_year && d.month >= 1U && d.month <= 12U &&
           d.day >= 1U && d.day <= days_in_month(d.year, d.month);
}

/// @brief Field-range check. second == 60 is accepted only if @p allow_leap_second and the
///        time is hh:59:60 (the minute a leap second can end; offsets may shift the hour).
[[nodiscard]] constexpr bool is_valid(const civil_time& t, bool allow_leap_second) noexcept
{
    if (!is_valid(t.date()) || t.hour > 23U || t.minute > 59U || t.nanosecond >= k_ns_per_s)
    {
        return false;
    }
    if (t.second == 60U)
    {
        return allow_leap_second;
    }
    return t.second <= 59U;
}

// ── day numbers ─────────────────────────────────────────────────

/// @brief Days since 1970-01-01. Precondition: is_valid(d) (unchecked; see to_days()).
[[nodiscard]] constexpr int64_t days_from_civil_unchecked(const civil_date& d) noexcept
{
    const unsigned m = d.month;
    const int64_t y = d.year - (m <= 2U ? 1 : 0);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t doy = (153U * (m > 2U ? m - 3U : m + 9U) + 2U) / 5U + d.day - 1U;
    const uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    return era * 146'097 + static_cast<int64_t>(doe) - 719'468;
}

/// @return Days since 1970-01-01, or errc::invalid_argument for an invalid date.
[[nodiscard]] constexpr result<int64_t> to_days(const civil_date& d) noexcept
{
    if (!is_valid(d))
    {
        return errc::invalid_argument;
    }
    return days_from_civil_unchecked(d);
}

/// Day numbers accepted by from_days(); all map to years inside [k_min_year, k_max_year].
inline constexpr int64_t k_min_days = -365'242'500'000'000;
inline constexpr int64_t k_max_days = 365'242'500'000'000;

/// @brief Date for a day number. Precondition: |z| within the year range (unchecked).
[[nodiscard]] constexpr civil_date civil_from_days_unchecked(int64_t z) noexcept
{
    z += 719'468;
    const int64_t era = (z >= 0 ? z : z - 146'096) / 146'097;
    const auto doe = static_cast<uint32_t>(z - era * 146'097);
    const uint32_t yoe = (doe - doe / 1460U + doe / 36'524U - doe / 146'096U) / 365U;
    const uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    const uint32_t mp = (5U * doy + 2U) / 153U;
    const uint32_t d = doy - (153U * mp + 2U) / 5U + 1U;
    const uint32_t m = mp < 10U ? mp + 3U : mp - 9U;
    const int64_t y = static_cast<int64_t>(yoe) + era * 400 + (m <= 2U ? 1 : 0);
    return civil_date{y, static_cast<uint8_t>(m), static_cast<uint8_t>(d)};
}

/// @return Date for a day number, or errc::out_of_range outside the supported year range.
[[nodiscard]] constexpr result<civil_date> from_days(int64_t z) noexcept
{
    if (z < k_min_days || z > k_max_days)
    {
        return errc::out_of_range;
    }
    const civil_date d = civil_from_days_unchecked(z);
    if (d.year < k_min_year || d.year > k_max_year)
    {
        return errc::out_of_range;
    }
    return d;
}

/// @brief ISO weekday of a day number: 1 = Monday .. 7 = Sunday. 1970-01-01 was a Thursday.
[[nodiscard]] constexpr uint8_t iso_weekday(int64_t days) noexcept
{
    const int64_t w = (days % 7 + 7 + 3) % 7; // 0 = Monday
    return static_cast<uint8_t>(w + 1);
}

/// @brief Day of year, 1..366. Precondition: is_valid(d).
[[nodiscard]] constexpr uint16_t day_of_year(const civil_date& d) noexcept
{
    const int64_t jan1 = days_from_civil_unchecked(civil_date{d.year, 1, 1});
    return static_cast<uint16_t>(days_from_civil_unchecked(d) - jan1 + 1);
}

/// @return Date for ordinal day @p yday (1..365/366) of @p year, or errc::invalid_argument.
[[nodiscard]] constexpr result<civil_date> from_ordinal(int64_t year, unsigned yday) noexcept
{
    if (year < k_min_year || year > k_max_year || yday < 1U ||
        yday > (is_leap_year(year) ? 366U : 365U))
    {
        return errc::invalid_argument;
    }
    const int64_t jan1 = days_from_civil_unchecked(civil_date{year, 1, 1});
    return civil_from_days_unchecked(jan1 + static_cast<int64_t>(yday) - 1);
}

namespace detail
{
/// Day number of the Monday that starts ISO week 1 of @p year (the week containing Jan 4).
[[nodiscard]] constexpr int64_t iso_week1_monday(int64_t year) noexcept
{
    const int64_t jan4 = days_from_civil_unchecked(civil_date{year, 1, 4});
    return jan4 - (iso_weekday(jan4) - 1);
}
} // namespace detail

/// @brief Number of ISO weeks (52 or 53) in week-numbering year @p year.
[[nodiscard]] constexpr uint8_t iso_weeks_in_year(int64_t year) noexcept
{
    return static_cast<uint8_t>(
        (detail::iso_week1_monday(year + 1) - detail::iso_week1_monday(year)) / 7);
}

/// @brief ISO week date of a valid civil date. Precondition: is_valid(d) and the year is not
///        at the extreme end of the supported range.
[[nodiscard]] constexpr iso_week_date to_iso_week(const civil_date& d) noexcept
{
    const int64_t days = days_from_civil_unchecked(d);
    int64_t wy = d.year;
    if (days >= detail::iso_week1_monday(wy + 1))
    {
        ++wy;
    }
    else if (days < detail::iso_week1_monday(wy))
    {
        --wy;
    }
    const int64_t week = (days - detail::iso_week1_monday(wy)) / 7 + 1;
    return iso_week_date{wy, static_cast<uint8_t>(week), iso_weekday(days)};
}

/// @return Civil date of an ISO week date, or errc::invalid_argument.
[[nodiscard]] constexpr result<civil_date> from_iso_week(const iso_week_date& w) noexcept
{
    if (w.year <= k_min_year || w.year >= k_max_year || w.weekday < 1U || w.weekday > 7U ||
        w.week < 1U || w.week > iso_weeks_in_year(w.year))
    {
        return errc::invalid_argument;
    }
    return civil_from_days_unchecked(detail::iso_week1_monday(w.year) + (w.week - 1) * 7 +
                                     (w.weekday - 1));
}

// ── std::chrono interop ─────────────────────────────────────────

/// @return The std::chrono date, or errc::out_of_range when the year exceeds std::chrono::year.
[[nodiscard]] constexpr result<std::chrono::year_month_day> to_std(const civil_date& d) noexcept
{
    if (!is_valid(d))
    {
        return errc::invalid_argument;
    }
    if (d.year < static_cast<int>(std::chrono::year::min()) ||
        d.year > static_cast<int>(std::chrono::year::max()))
    {
        return errc::out_of_range;
    }
    return std::chrono::year_month_day{std::chrono::year{static_cast<int>(d.year)},
                                       std::chrono::month{d.month}, std::chrono::day{d.day}};
}

/// @return The civil date, or errc::invalid_argument when !ymd.ok().
[[nodiscard]] constexpr result<civil_date> from_std(const std::chrono::year_month_day& ymd) noexcept
{
    if (!ymd.ok())
    {
        return errc::invalid_argument;
    }
    return civil_date{static_cast<int>(ymd.year()),
                      static_cast<uint8_t>(static_cast<unsigned>(ymd.month())),
                      static_cast<uint8_t>(static_cast<unsigned>(ymd.day()))};
}

} // namespace chronos::calendar
