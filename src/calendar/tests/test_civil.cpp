// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/civil.hpp"
#include "chronos/calendar/instant.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>

namespace chronos::calendar
{
namespace
{

#include "calendar_vectors.inc"

using namespace std::chrono;

// Compile-time checks double as freestanding/constexpr evidence.
static_assert(days_from_civil_unchecked(civil_date{1970, 1, 1}) == 0);
static_assert(days_from_civil_unchecked(civil_date{2000, 3, 1}) == 11'017);
static_assert(civil_from_days_unchecked(-1) == civil_date{1969, 12, 31});
static_assert(is_leap_year(2000) && !is_leap_year(1900) && is_leap_year(-4) && is_leap_year(0));
static_assert(days_in_month(2024, 2) == 29 && days_in_month(2023, 2) == 28 &&
              days_in_month(2023, 13) == 0);
static_assert(iso_weekday(0) == 4); // Thursday
static_assert(to_std(civil_date{2038, 1, 19}).value() == year_month_day{2038y / January / 19});

TEST(civil, matches_independent_reference_vectors)
{
    for (const civil_vector& v : k_civil_vectors)
    {
        const civil_date d{v.year, v.month, v.day};
        const result<int64_t> days = to_days(d);
        ASSERT_TRUE(days.has_value()) << v.year;
        EXPECT_EQ(days.value(), v.days) << v.year << '-' << int{v.month} << '-' << int{v.day};
        EXPECT_EQ(from_days(v.days).value(), d);
        const iso_week_date w = to_iso_week(d);
        EXPECT_EQ(w, (iso_week_date{v.iso_year, v.iso_week, v.iso_weekday})) << v.year;
        EXPECT_EQ(from_iso_week(w).value(), d);
        EXPECT_EQ(from_ordinal(v.year, day_of_year(d)).value(), d);
    }
}

TEST(civil, round_trips_every_day_across_two_cycles)
{
    // 800 years around the epoch, every day: catches off-by-one at every month boundary.
    const int64_t start = days_from_civil_unchecked(civil_date{1600, 1, 1});
    const int64_t stop = days_from_civil_unchecked(civil_date{2400, 1, 1});
    civil_date expect{1600, 1, 1};
    for (int64_t z = start; z < stop; ++z)
    {
        const civil_date d = civil_from_days_unchecked(z);
        ASSERT_EQ(d, expect) << z;
        ASSERT_EQ(days_from_civil_unchecked(d), z);
        if (++expect.day > days_in_month(expect.year, expect.month))
        {
            expect.day = 1;
            if (++expect.month > 12)
            {
                expect.month = 1;
                ++expect.year;
            }
        }
    }
}

TEST(civil, std_chrono_agrees_where_it_applies)
{
    for (int y = -32767; y <= 32767; y += 97)
    {
        for (unsigned m = 1; m <= 12; ++m)
        {
            const year_month_day ymd{year{y}, month{m}, day{1}};
            const civil_date d = from_std(ymd).value();
            EXPECT_EQ(days_from_civil_unchecked(d), sys_days{ymd}.time_since_epoch().count());
            EXPECT_EQ(to_std(d).value(), ymd);
        }
    }
    EXPECT_EQ(to_std(civil_date{40000, 1, 1}).error(), errc::out_of_range);
    EXPECT_EQ(from_std(year{2023} / February / 29).error(), errc::invalid_argument);
}

TEST(civil, validation_rejects_bad_fields)
{
    EXPECT_EQ(to_days(civil_date{2023, 2, 29}).error(), errc::invalid_argument);
    EXPECT_EQ(to_days(civil_date{2023, 0, 1}).error(), errc::invalid_argument);
    EXPECT_EQ(to_days(civil_date{2023, 4, 31}).error(), errc::invalid_argument);
    EXPECT_EQ(to_days(civil_date{k_max_year + 1, 1, 1}).error(), errc::invalid_argument);
    EXPECT_TRUE(to_days(civil_date{k_max_year, 12, 31}).has_value());
    EXPECT_TRUE(to_days(civil_date{k_min_year, 1, 1}).has_value());
    EXPECT_EQ(from_days(k_max_days + 1).error(), errc::out_of_range);
    EXPECT_EQ(from_ordinal(2023, 366).error(), errc::invalid_argument);
    EXPECT_TRUE(from_ordinal(2024, 366).has_value());
    EXPECT_EQ(from_iso_week(iso_week_date{2021, 53, 1}).error(), errc::invalid_argument);
    EXPECT_TRUE(from_iso_week(iso_week_date{2020, 53, 7}).has_value());
    EXPECT_FALSE(is_valid(civil_time{2024, 1, 1, 24, 0, 0, 0}, true));
    EXPECT_FALSE(is_valid(civil_time{2024, 1, 1, 23, 59, 60, 0}, false));
    EXPECT_TRUE(is_valid(civil_time{2024, 1, 1, 23, 59, 60, 0}, true));
    EXPECT_FALSE(is_valid(civil_time{2024, 1, 1, 0, 0, 0, 1'000'000'000}, true));
}

TEST(civil, iso_week_year_boundaries)
{
    EXPECT_EQ(to_iso_week(civil_date{2021, 1, 3}), (iso_week_date{2020, 53, 7}));
    EXPECT_EQ(to_iso_week(civil_date{2024, 12, 30}), (iso_week_date{2025, 1, 1}));
    EXPECT_EQ(to_iso_week(civil_date{2005, 1, 1}), (iso_week_date{2004, 53, 6}));
    EXPECT_EQ(iso_weeks_in_year(2020), 53);
    EXPECT_EQ(iso_weeks_in_year(2021), 52);
}

TEST(civil, posix_year_2038_and_beyond)
{
    // 2^31 - 1 and the first second after it, where 32-bit time_t wraps.
    EXPECT_EQ(to_civil(posix_instant{2'147'483'647, 0}).value(),
              (civil_time{2038, 1, 19, 3, 14, 7, 0}));
    EXPECT_EQ(to_civil(posix_instant{2'147'483'648, 0}).value(),
              (civil_time{2038, 1, 19, 3, 14, 8, 0}));
    EXPECT_EQ(to_posix(civil_time{2106, 2, 7, 6, 28, 16, 0}).value().seconds, 4'294'967'296);
    EXPECT_EQ(to_posix(civil_time{2262, 4, 11, 23, 47, 17, 0}).value().seconds, 9'223'372'037);
}

TEST(civil, posix_before_1970)
{
    EXPECT_EQ(to_civil(posix_instant{-1, 999'999'999}).value(),
              (civil_time{1969, 12, 31, 23, 59, 59, 999'999'999}));
    EXPECT_EQ(to_posix(civil_time{1900, 1, 1, 0, 0, 0, 0}).value().seconds, -2'208'988'800);
    EXPECT_EQ(to_posix(civil_time{1, 1, 1, 0, 0, 0, 0}).value().seconds, -62'135'596'800);
    EXPECT_EQ(to_posix(civil_time{0, 3, 1, 0, 0, 0, 0}).value().seconds,
              -719'468 * k_seconds_per_day);
}

TEST(civil, posix_offsets_shift_the_local_fields)
{
    const posix_instant t{0, 5};
    EXPECT_EQ(to_civil(t, 3600).value(), (civil_time{1970, 1, 1, 1, 0, 0, 5}));
    EXPECT_EQ(to_civil(t, -1).value(), (civil_time{1969, 12, 31, 23, 59, 59, 5}));
    EXPECT_EQ(to_posix(civil_time{1970, 1, 1, 1, 0, 0, 5}, 3600).value(), t);
    EXPECT_EQ(to_posix(civil_time{1970, 1, 1, 0, 0, 0, 0}, 86'400).error(), errc::invalid_argument);
    EXPECT_EQ(to_posix(civil_time{2016, 12, 31, 23, 59, 60, 0}).error(), errc::invalid_argument);
}

TEST(civil, full_int64_seconds_range)
{
    constexpr int64_t k_max = std::numeric_limits<int64_t>::max();
    constexpr int64_t k_min = std::numeric_limits<int64_t>::min();
    const civil_time hi = to_civil(posix_instant{k_max, 999'999'999}).value();
    EXPECT_EQ(hi, (civil_time{292'277'026'596, 12, 4, 15, 30, 7, 999'999'999}));
    EXPECT_EQ(to_posix(hi).value().seconds, k_max);
    const civil_time lo = to_civil(posix_instant{k_min, 0}).value();
    EXPECT_EQ(lo, (civil_time{-292'277'022'657, 1, 27, 8, 29, 52, 0}));
    EXPECT_EQ(to_posix(lo).value().seconds, k_min);
    EXPECT_EQ(to_posix(civil_time{292'277'026'597, 1, 1, 0, 0, 0, 0}).error(), errc::overflow);
    // Civil fields reach past the int64 seconds range, so a positive offset still works.
    EXPECT_EQ(to_civil(posix_instant{k_max, 0}, 3600).value().hour, 16);
}

TEST(civil, million_year_dates)
{
    const civil_date d{1'000'000, 2, 29};
    ASSERT_TRUE(is_leap_year(1'000'000));
    const int64_t z = to_days(d).value();
    EXPECT_EQ(from_days(z).value(), d);
    const civil_date n{-1'000'000, 3, 1};
    EXPECT_EQ(from_days(to_days(n).value()).value(), n);
    EXPECT_EQ(to_days(d).value() - to_days(civil_date{-1'000'000, 2, 29}).value(), 146'097 * 5'000);
}

} // namespace
} // namespace chronos::calendar
