// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/instant.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <type_traits>

namespace chronos::calendar
{
namespace
{

template <typename A, typename B>
concept comparable = requires(A a, B b) { a == b; };

static_assert(!comparable<posix_instant, utc_instant>);
static_assert(!std::is_convertible_v<tai_instant, gps_instant>);

TEST(instant, realtime_round_trip_and_overflow)
{
    const realtime_time r{nanoseconds{-1}};
    const posix_instant p = from_realtime(r);
    EXPECT_EQ(p, (posix_instant{-1, 999'999'999}));
    EXPECT_EQ(to_realtime(p).value(), r);
    EXPECT_EQ(
        to_realtime(posix_instant{9'223'372'036, 854'775'807}).value().time_since_epoch().count(),
        std::numeric_limits<int64_t>::max());
    EXPECT_EQ(to_realtime(posix_instant{9'223'372'036, 854'775'808}).error(), errc::overflow);
    EXPECT_EQ(
        to_realtime(posix_instant{-9'223'372'037, 145'224'192}).value().time_since_epoch().count(),
        std::numeric_limits<int64_t>::min());
    EXPECT_EQ(to_realtime(posix_instant{-9'223'372'037, 145'224'191}).error(), errc::overflow);
    const chronos::tai_time t{nanoseconds{37'000'000'001}};
    EXPECT_EQ(to_core_tai(from_core_tai(t)).value(), t);
}

TEST(instant, gps_is_tai_minus_19_from_1980_01_06)
{
    // [time.clock.gps] example: 2000-01-01 00:00:00 UTC == 2000-01-01 00:00:13 GPS.
    const tai_instant tai{946'684'800 + 32, 0};
    const gps_instant g = to_gps(tai).value();
    EXPECT_EQ(g.seconds, 946'684'800 + 13 - k_gps_epoch_posix);
    EXPECT_EQ(to_tai(g).value(), tai);
    EXPECT_EQ(to_gps(tai_instant{std::numeric_limits<int64_t>::min(), 0}).error(), errc::overflow);
}

TEST(instant, gps_week_and_time_of_week)
{
    const gps_week_time w = to_week_time(gps_instant{2'000 * k_seconds_per_week + 3'600, 7});
    EXPECT_EQ(w, (gps_week_time{2'000, 3'600, 7}));
    EXPECT_EQ(from_week_time(w).value(), (gps_instant{2'000 * k_seconds_per_week + 3'600, 7}));
    EXPECT_EQ(to_week_time(gps_instant{-1, 0}), (gps_week_time{-1, 604'799, 0}));
    EXPECT_EQ(from_week_time(gps_week_time{0, 604'800, 0}).error(), errc::invalid_argument);
}

TEST(instant, gps_week_rollover_resolution)
{
    // Second rollover: week 2048 (2019-04-07) is transmitted as 0 in the 10-bit field.
    EXPECT_EQ(resolve_gps_week(0, 10, 2'040).value(), 2'048);
    EXPECT_EQ(resolve_gps_week(1'023, 10, 2'050).value(), 2'047);
    EXPECT_EQ(resolve_gps_week(100, 10, 2'400).value(), 2'148);
    EXPECT_EQ(resolve_gps_week(100, 13, 2'400).value(), 100);
    EXPECT_EQ(resolve_gps_week(1'024, 10, 2'400).error(), errc::invalid_argument);
    EXPECT_EQ(resolve_gps_week(1, 0, 2'400).error(), errc::invalid_argument);
}

TEST(instant, ntp_eras)
{
    // Era 1 starts 2036-02-07T06:28:16Z = POSIX 2085978496.
    EXPECT_EQ(to_ntp(2'085'978'495).value(), (ntp_era_seconds{0, 0xFFFF'FFFFU}));
    EXPECT_EQ(to_ntp(2'085'978'496).value(), (ntp_era_seconds{1, 0}));
    EXPECT_EQ(to_ntp(k_ntp_epoch_posix - 1).value(), (ntp_era_seconds{-1, 0xFFFF'FFFFU}));
    EXPECT_EQ(from_ntp(ntp_era_seconds{1, 5}), 2'085'978'501);
    // The era is chosen so the result lies within 2^31 s (about 68 years) of the pivot.
    EXPECT_EQ(resolve_ntp_seconds(5, 1'900'000'000).value(), 2'085'978'501);
    EXPECT_EQ(resolve_ntp_seconds(5, 946'684'800).value(), 2'085'978'501); // 1900 is > 68 y away
    EXPECT_EQ(resolve_ntp_seconds(0x8000'0000U, 0).value(), -61'505'152);
    EXPECT_EQ(resolve_ntp_seconds(0xFFFF'FFFFU, 2'085'978'496).value(), 2'085'978'495);
    EXPECT_EQ(resolve_ntp_seconds(0, std::numeric_limits<int64_t>::max()).error(),
              errc::out_of_range);
}

} // namespace
} // namespace chronos::calendar
