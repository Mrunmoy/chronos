// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file civil.hpp
/// @brief Shared proleptic-Gregorian day-number arithmetic (implementation detail).
///
/// Single implementation behind chronos::calendar (the public civil-date API, with range checks
/// and result types) and chronos::gnss (which must not depend on calendar). Not a public API:
/// applications use chronos::calendar.
///
/// Day numbers count days since 1970-01-01, like std::chrono::sys_days. The day/date
/// algorithms are the public-domain ones described by H. Hinnant ("chrono-Compatible Low-Level
/// Date Algorithms"), widened to int64 years. All functions are constexpr, allocation-free and
/// callable from any context.

#pragma once

#include <cstdint>

namespace chronos::core::detail
{

inline constexpr int64_t k_seconds_per_day = 86'400;

/// @brief Division rounding toward negative infinity.
/// @warning Preconditions (unchecked): b != 0 and not (a == INT64_MIN && b == -1).
[[nodiscard]] constexpr int64_t floor_div(int64_t a, int64_t b) noexcept
{
    const int64_t q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

/// @brief Remainder matching floor_div(): same sign as @p b (non-negative for b > 0).
///        Safe for a == INT64_MIN. Precondition (unchecked): b != 0.
[[nodiscard]] constexpr int64_t floor_mod(int64_t a, int64_t b) noexcept
{
    const int64_t r = a % b; // no multiplication: safe for INT64_MIN
    return (r != 0 && ((r < 0) != (b < 0))) ? r + b : r;
}

[[nodiscard]] constexpr bool is_leap_year(int64_t y) noexcept
{
    return (y % 4 == 0) && ((y % 100 != 0) || (y % 400 == 0));
}

/// @return Days in month @p m (1..12) of year @p y; 0 for an invalid month.
[[nodiscard]] constexpr unsigned days_in_month(int64_t y, unsigned m) noexcept
{
    constexpr unsigned k_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1U || m > 12U)
    {
        return 0U;
    }
    return (m == 2U && is_leap_year(y)) ? 29U : k_days[m - 1U];
}

/// @brief Month and day range check for any year (callers bound the year themselves).
[[nodiscard]] constexpr bool is_valid_date(int64_t y, unsigned m, unsigned d) noexcept
{
    return m >= 1U && m <= 12U && d >= 1U && d <= days_in_month(y, m);
}

/// @brief Days since 1970-01-01 of a proleptic-Gregorian date.
/// @warning Preconditions (unchecked): is_valid_date(y, m, d) and |y| <= 10^12.
[[nodiscard]] constexpr int64_t days_from_civil(int64_t y, unsigned m, unsigned d) noexcept
{
    y -= (m <= 2U) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t doy = (153U * (m > 2U ? m - 3U : m + 9U) + 2U) / 5U + d - 1U;
    const uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    return era * 146'097 + static_cast<int64_t>(doe) - 719'468;
}

/// @brief Year, month (1..12) and day (1..31) produced by civil_from_days().
struct ymd
{
    int64_t year{1970};
    unsigned month{1};
    unsigned day{1};

    [[nodiscard]] constexpr bool operator==(const ymd&) const noexcept = default;
};

/// @brief Inverse of days_from_civil().
/// @warning Precondition (unchecked): |z| <= 365'242'500'000'000 (years within +-10^12).
[[nodiscard]] constexpr ymd civil_from_days(int64_t z) noexcept
{
    z += 719'468;
    const int64_t era = (z >= 0 ? z : z - 146'096) / 146'097;
    const auto doe = static_cast<uint32_t>(z - era * 146'097);
    const uint32_t yoe = (doe - doe / 1460U + doe / 36'524U - doe / 146'096U) / 365U;
    const uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    const uint32_t mp = (5U * doy + 2U) / 153U;
    const uint32_t d = doy - (153U * mp + 2U) / 5U + 1U;
    const uint32_t m = mp < 10U ? mp + 3U : mp - 9U;
    return ymd{static_cast<int64_t>(yoe) + era * 400 + (m <= 2U ? 1 : 0), m, d};
}

} // namespace chronos::core::detail
