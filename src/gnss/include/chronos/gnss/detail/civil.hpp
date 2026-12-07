// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file civil.hpp
/// @brief Minimal proleptic-Gregorian civil date <-> day-count arithmetic private to gnss.
///
/// Algorithms: Howard Hinnant, "chrono-Compatible Low-Level Date Algorithms"
/// (days_from_civil / civil_from_days, released to the public domain). Kept private to this
/// module so chronos::gnss does not depend on chronos::calendar; integration may replace it
/// with the calendar module's equivalent.

#pragma once

#include <cstdint>

namespace chronos::gnss::detail
{

struct civil_date
{
    int64_t year{1970};
    uint32_t month{1}; ///< 1..12
    uint32_t day{1};   ///< 1..31

    [[nodiscard]] constexpr bool operator==(const civil_date&) const noexcept = default;
};

inline constexpr int64_t k_seconds_per_day = 86'400;

[[nodiscard]] constexpr bool is_leap_year(int64_t y) noexcept
{
    return (y % 4 == 0) && ((y % 100 != 0) || (y % 400 == 0));
}

[[nodiscard]] constexpr uint32_t days_in_month(int64_t y, uint32_t m) noexcept
{
    constexpr uint32_t k_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1U || m > 12U)
    {
        return 0U;
    }
    return (m == 2U && is_leap_year(y)) ? 29U : k_days[m - 1U];
}

[[nodiscard]] constexpr bool is_valid_date(int64_t y, uint32_t m, uint32_t d) noexcept
{
    return m >= 1U && m <= 12U && d >= 1U && d <= days_in_month(y, m);
}

/// @brief Days since 1970-01-01 of a proleptic-Gregorian date.
/// @warning Precondition: is_valid_date(); |year| below 2^40.
[[nodiscard]] constexpr int64_t days_from_civil(int64_t y, uint32_t m, uint32_t d) noexcept
{
    y -= (m <= 2U) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t mp = (m > 2U) ? m - 3U : m + 9U;
    const uint32_t doy = (153U * mp + 2U) / 5U + d - 1U;
    const uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    return era * 146'097 + static_cast<int64_t>(doe) - 719'468;
}

/// @brief Inverse of days_from_civil().
[[nodiscard]] constexpr civil_date civil_from_days(int64_t z) noexcept
{
    z += 719'468;
    const int64_t era = (z >= 0 ? z : z - 146'096) / 146'097;
    const auto doe = static_cast<uint32_t>(z - era * 146'097);
    const uint32_t yoe = (doe - doe / 1460U + doe / 36'524U - doe / 146'096U) / 365U;
    const int64_t y = static_cast<int64_t>(yoe) + era * 400;
    const uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    const uint32_t mp = (5U * doy + 2U) / 153U;
    const uint32_t d = doy - (153U * mp + 2U) / 5U + 1U;
    const uint32_t m = (mp < 10U) ? mp + 3U : mp - 9U;
    return civil_date{y + ((m <= 2U) ? 1 : 0), m, d};
}

/// @brief Division rounding toward negative infinity (d > 0).
[[nodiscard]] constexpr int64_t floor_div(int64_t n, int64_t d) noexcept
{
    const int64_t q = n / d;
    return (n % d != 0 && n < 0) ? q - 1 : q;
}

/// @brief Non-negative remainder matching floor_div() (d > 0).
[[nodiscard]] constexpr int64_t floor_mod(int64_t n, int64_t d) noexcept
{
    return n - floor_div(n, d) * d;
}

} // namespace chronos::gnss::detail
