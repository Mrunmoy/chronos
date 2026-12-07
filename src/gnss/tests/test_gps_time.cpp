// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/detail/civil.hpp"
#include "chronos/gnss/gps_time.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace chronos::gnss
{
namespace
{

struct civil_vector
{
    int64_t year;
    uint32_t month;
    uint32_t day;
    int64_t unix_days;
};
struct gps_utc_vector
{
    uint32_t week;
    int64_t tow_ns;
    int16_t leap;
    int64_t unix_ns;
};
struct week_vector
{
    uint32_t truncated;
    uint32_t bits;
    uint32_t pivot;
    uint32_t forward;
    uint32_t nearest;
};

#include "gnss_time_vectors.inc"

constexpr int64_t k_ns = 1'000'000'000;

TEST(civil, matches_independent_reference)
{
    for (const auto& v : k_civil_vectors)
    {
        ASSERT_TRUE(detail::is_valid_date(v.year, v.month, v.day));
        EXPECT_EQ(detail::days_from_civil(v.year, v.month, v.day), v.unix_days) << v.year;
        const detail::civil_date c = detail::civil_from_days(v.unix_days);
        EXPECT_EQ(c, (detail::civil_date{v.year, v.month, v.day}));
    }
}

TEST(civil, validity_and_floor_helpers)
{
    EXPECT_FALSE(detail::is_valid_date(1900, 2, 29));
    EXPECT_TRUE(detail::is_valid_date(2000, 2, 29));
    EXPECT_FALSE(detail::is_valid_date(2021, 4, 31));
    EXPECT_FALSE(detail::is_valid_date(2021, 13, 1));
    EXPECT_FALSE(detail::is_valid_date(2021, 0, 1));
    EXPECT_EQ(detail::floor_div(-1, 86400), -1);
    EXPECT_EQ(detail::floor_mod(-1, 86400), 86399);
    EXPECT_EQ(detail::floor_div(86400, 86400), 1);
}

TEST(gps_time, utc_conversion_matches_reference_and_round_trips)
{
    for (const auto& v : k_gps_utc_vectors)
    {
        const auto r = gps_to_utc(gps_time{v.week, v.tow_ns}, v.leap);
        ASSERT_TRUE(r.has_value());
        EXPECT_EQ(r.value().time_since_epoch().count(), v.unix_ns);
        const auto back = utc_to_gps(r.value(), v.leap);
        ASSERT_TRUE(back.has_value());
        EXPECT_EQ(back.value(), (gps_time{v.week, v.tow_ns}));
    }
}

TEST(gps_time, rejects_invalid_time_of_week_and_pre_epoch)
{
    EXPECT_EQ(gps_to_utc(gps_time{10, -1}, 0).error(), errc::out_of_range);
    EXPECT_EQ(gps_to_utc(gps_time{10, k_ns_per_week}, 0).error(), errc::out_of_range);
    EXPECT_EQ(gps_to_utc(gps_time{UINT32_MAX, 0}, 18).error(), errc::overflow);
    EXPECT_EQ(utc_to_gps(realtime_time{}, 0).error(), errc::out_of_range);
}

TEST(gps_time, rollover_1999_and_2019_and_2038)
{
    // Week 1024 began at 1999-08-21T23:59:47Z (GPS - UTC = 13 s).
    EXPECT_EQ(gps_to_utc(gps_time{1024, 0}, 13).value().time_since_epoch().count(),
              935'279'987 * k_ns);
    // Week 2048 began at 2019-04-06T23:59:42Z (GPS - UTC = 18 s).
    EXPECT_EQ(gps_to_utc(gps_time{2048, 0}, 18).value().time_since_epoch().count(),
              1'554'595'182 * k_ns);
    // Week 3072 begins at 2038-11-21T00:00:00 GPS.
    const uint32_t w3072 = gps_week_of_date(2038, 11, 21).value();
    EXPECT_EQ(w3072, 3072U);

    // A receiver reporting 10-bit week 0..few just after the 2019 rollover, with a pivot set to
    // its build date in 2018, resolves to 2048+, never 1024 (the 1999 era).
    const uint32_t pivot_2018 = gps_week_of_date(2018, 6, 1).value();
    EXPECT_EQ(resolve_week(0, 10, pivot_2018, week_window::forward_from_pivot).value(), 2048U);
    EXPECT_EQ(resolve_week(1023, 10, pivot_2018, week_window::forward_from_pivot).value(), 2047U);
    EXPECT_EQ(resolve_week(0, 10, pivot_2018, week_window::nearest_to_pivot).value(), 2048U);
    // Same receiver, next rollover: forward-from-pivot fails over (era of 2019-2038 only).
    const uint32_t pivot_2037 = gps_week_of_date(2037, 1, 1).value();
    EXPECT_EQ(resolve_week(5, 10, pivot_2037, week_window::forward_from_pivot).value(), 3077U);
    EXPECT_EQ(resolve_week(1020, 10, pivot_2037, week_window::forward_from_pivot).value(),
              3068U);
    // Stale pivot (2018) after the 2038 rollover is the classic failure: the result is wrong by
    // exactly 1024 weeks; documented, not detectable here.
    EXPECT_EQ(resolve_week(5, 10, pivot_2018, week_window::forward_from_pivot).value(), 2053U);
}

TEST(gps_time, week_resolution_matches_reference)
{
    for (const auto& v : k_week_vectors)
    {
        EXPECT_EQ(resolve_week(v.truncated, v.bits, v.pivot, week_window::forward_from_pivot)
                      .value(),
                  v.forward)
            << v.truncated << " " << v.bits << " " << v.pivot;
        EXPECT_EQ(
            resolve_week(v.truncated, v.bits, v.pivot, week_window::nearest_to_pivot).value(),
            v.nearest)
            << v.truncated << " " << v.bits << " " << v.pivot;
    }
}

TEST(gps_time, week_resolution_rejects_bad_arguments)
{
    EXPECT_EQ(resolve_week(1024, 10, 2000, week_window::forward_from_pivot).error(),
              errc::invalid_argument);
    EXPECT_EQ(resolve_week(0, 0, 2000, week_window::forward_from_pivot).error(),
              errc::invalid_argument);
    EXPECT_EQ(resolve_week(0, 21, 2000, week_window::forward_from_pivot).error(),
              errc::invalid_argument);
    EXPECT_EQ(resolve_week(0, 10, UINT32_MAX, week_window::forward_from_pivot).error(),
              errc::out_of_range);
    EXPECT_EQ(gps_week_of_date(2021, 2, 29).error(), errc::invalid_argument);
    EXPECT_EQ(gps_week_of(realtime_time{}), 0U);
}

} // namespace
} // namespace chronos::gnss
