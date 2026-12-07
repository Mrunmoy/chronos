// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/detail/civil.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <limits>

namespace chronos::core::detail
{
namespace
{

TEST(core_civil, matches_std_chrono_over_every_day_of_years_minus_1000_to_3000)
{
    // Independent reference: the standard library's sys_days <-> year_month_day conversion.
    using namespace std::chrono;
    const int64_t first = days_from_civil(-1000, 1, 1);
    const int64_t final_day = days_from_civil(3000, 12, 31);
    ASSERT_EQ(first, sys_days{year{-1000} / January / 1}.time_since_epoch().count());
    for (int64_t z = first; z <= final_day; ++z)
    {
        const year_month_day ref{sys_days{days{z}}};
        const ymd got = civil_from_days(z);
        ASSERT_EQ(got.year, static_cast<int>(ref.year())) << z;
        ASSERT_EQ(got.month, static_cast<unsigned>(ref.month())) << z;
        ASSERT_EQ(got.day, static_cast<unsigned>(ref.day())) << z;
        ASSERT_EQ(days_from_civil(got.year, got.month, got.day), z);
        ASSERT_EQ(days_in_month(got.year, got.month),
                  static_cast<unsigned>((ref.year() / ref.month() / std::chrono::last).day()));
        ASSERT_EQ(is_leap_year(got.year), ref.year().is_leap());
    }
}

TEST(core_civil, round_trips_at_the_documented_range_ends)
{
    constexpr int64_t k_max_days = 365'242'500'000'000;
    for (const int64_t z : {-k_max_days, int64_t{-1}, int64_t{0}, k_max_days})
    {
        const ymd d = civil_from_days(z);
        EXPECT_TRUE(is_valid_date(d.year, d.month, d.day));
        EXPECT_EQ(days_from_civil(d.year, d.month, d.day), z);
    }
    static_assert(civil_from_days(0) == ymd{1970, 1, 1});
    static_assert(days_from_civil(2000, 3, 1) == 11'017);
}

TEST(core_civil, validity)
{
    EXPECT_FALSE(is_valid_date(1900, 2, 29));
    EXPECT_TRUE(is_valid_date(2000, 2, 29));
    EXPECT_FALSE(is_valid_date(2021, 4, 31));
    EXPECT_FALSE(is_valid_date(2021, 13, 1));
    EXPECT_FALSE(is_valid_date(2021, 0, 1));
    EXPECT_FALSE(is_valid_date(2021, 1, 0));
    EXPECT_EQ(days_in_month(2021, 0), 0U);
    EXPECT_EQ(days_in_month(2021, 13), 0U);
}

TEST(core_civil, floor_div_and_mod)
{
    constexpr int64_t k_min = std::numeric_limits<int64_t>::min();
    EXPECT_EQ(floor_div(-1, 86'400), -1);
    EXPECT_EQ(floor_mod(-1, 86'400), 86'399);
    EXPECT_EQ(floor_div(86'400, 86'400), 1);
    EXPECT_EQ(floor_div(7, -2), -4);
    EXPECT_EQ(floor_mod(7, -2), -1);
    EXPECT_EQ(floor_div(-7, -2), 3);
    EXPECT_EQ(floor_mod(-7, -2), -1);
    EXPECT_EQ(floor_mod(k_min, 86'400), 86'400 + k_min % 86'400);
    for (int64_t a = -50; a <= 50; ++a)
    {
        for (const int64_t b : {int64_t{-7}, int64_t{-1}, int64_t{1}, int64_t{3}, int64_t{10}})
        {
            EXPECT_EQ(floor_div(a, b) * b + floor_mod(a, b), a);
            EXPECT_LE(static_cast<double>(floor_div(a, b)),
                      static_cast<double>(a) / static_cast<double>(b));
        }
    }
}

} // namespace
} // namespace chronos::core::detail
