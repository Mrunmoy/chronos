// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/default_leap_table.hpp"
#include "chronos/calendar/leap_table.hpp"
#include "chronos/calendar/rfc3339.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstring>

namespace chronos::calendar
{
namespace
{

#include "calendar_vectors.inc"

constexpr int64_t k_2017 = 1'483'228'800; // 2017-01-01T00:00:00Z, TAI-UTC 36 -> 37

[[nodiscard]] std::span<const char> text(const char* s) noexcept
{
    return {s, std::strlen(s)};
}

// [time.clock.utc] example values, checked at compile time against the generated table.
static_assert(default_leap_table().to_utc(posix_instant{946'684'800, 0}).value().seconds ==
              946'684'822);
static_assert(default_leap_table().tai_minus_utc(posix_instant{k_2017, 0}).value() == 37);

TEST(leap_table, default_table_matches_reference_vectors)
{
    const leap_table t = default_leap_table();
    for (const leap_vector& v : k_leap_vectors)
    {
        const posix_instant p{v.posix, 123};
        EXPECT_EQ(t.tai_minus_utc(p).value(), v.tai_minus_utc) << v.posix;
        const utc_instant u = t.to_utc(p).value();
        EXPECT_EQ(u.seconds, v.utc) << v.posix;
        EXPECT_EQ(t.to_posix(u).value(), p);
        const tai_instant tai = t.to_tai(p).value();
        EXPECT_EQ(tai.seconds, v.posix + v.tai_minus_utc);
        EXPECT_EQ(to_gps(tai).value().seconds, v.gps);
        EXPECT_EQ(t.to_posix(tai).value(), p);
    }
}

TEST(leap_table, every_leap_second_is_named_2359_60)
{
    const leap_table t = default_leap_table();
    for (const leap_second_vector& v : k_leap_second_vectors)
    {
        const date_time dt = parse_rfc3339(text(v.text)).value();
        const utc_instant u = to_utc(t, dt).value();
        EXPECT_EQ(u.seconds, v.utc) << v.text;
        EXPECT_EQ(t.to_civil(u).value(), dt.local) << v.text;
        // Neighbours are 23:59:59 and 00:00:00, one SI second away on each side.
        EXPECT_EQ(t.to_civil(utc_instant{v.utc - 1, 0}).value().second, 59);
        EXPECT_EQ(t.to_civil(utc_instant{v.utc + 1, 0}).value().second, 0);
        EXPECT_EQ(t.to_tai(utc_instant{v.utc + 1, 0}).value().seconds - t.to_tai(u).value().seconds,
                  1);
    }
}

TEST(leap_table, posix_mapping_inside_leap_second)
{
    const leap_table t = default_leap_table();
    const utc_instant leap = t.to_utc(civil_time{2016, 12, 31, 23, 59, 60, 0}).value();
    const utc_instant mid{leap.seconds, 500'000'000};
    EXPECT_EQ(t.to_posix(mid, leap_mapping::clamp).value(),
              (posix_instant{k_2017 - 1, 999'999'999}));
    EXPECT_EQ(t.to_posix(mid, leap_mapping::repeat).value(),
              (posix_instant{k_2017 - 1, 500'000'000}));
    EXPECT_EQ(t.to_posix(mid, leap_mapping::reject).error(), errc::out_of_range);
    // [time.clock.utc] from_sys: exactly the insertion date counts the leap second as inserted.
    EXPECT_EQ(t.to_utc(posix_instant{k_2017, 0}).value().seconds, leap.seconds + 1);
    EXPECT_EQ(t.leap_at_end_of_day(posix_instant{k_2017 - 10, 0}).value(), leap_indicator::insert);
    EXPECT_EQ(t.leap_at_end_of_day(posix_instant{k_2017, 0}).value(), leap_indicator::none);
}

TEST(leap_table, leap_second_with_offset_and_nonexistent_leap)
{
    const leap_table t = default_leap_table();
    // 23:59:60Z is 00:59:60+01:00 (RFC 3339 section 5.7).
    EXPECT_EQ(t.to_utc(civil_time{2017, 1, 1, 0, 59, 60, 0}, 3600).value(),
              t.to_utc(civil_time{2016, 12, 31, 23, 59, 60, 0}).value());
    EXPECT_EQ(t.to_civil(t.to_utc(civil_time{2016, 12, 31, 23, 59, 60, 0}).value(), 3600).value(),
              (civil_time{2017, 1, 1, 0, 59, 60, 0}));
    EXPECT_EQ(t.to_utc(civil_time{2018, 12, 31, 23, 59, 60, 0}).error(), errc::out_of_range);
}

TEST(leap_table, missing_and_stale_data_are_reported_not_guessed)
{
    const leap_table empty;
    EXPECT_EQ(empty.to_utc(posix_instant{k_2017, 0}).error(), errc::unsynchronised);
    EXPECT_EQ(empty.to_tai(utc_instant{k_2017, 0}).error(), errc::unsynchronised);
    EXPECT_EQ(empty.to_utc(civil_time{2016, 12, 31, 23, 59, 60, 0}).error(), errc::unsynchronised);

    const leap_table t = default_leap_table();
    const posix_instant exp{t.expires(), 0};
    EXPECT_TRUE(t.expired(exp));
    EXPECT_EQ(t.to_utc(exp).error(), errc::stale);
    EXPECT_EQ(t.to_tai(exp).error(), errc::stale);
    EXPECT_EQ(t.to_posix(tai_instant{exp.seconds + 37, 0}).error(), errc::stale);
    EXPECT_EQ(t.tai_minus_utc(posix_instant{exp.seconds - 1, 999'999'999}).value(), 37);
    EXPECT_EQ(t.leap_at_end_of_day(posix_instant{exp.seconds - 1, 0}).error(), errc::stale);
    // TAI before 1972 is not extrapolated; POSIX<->UTC is the identity there.
    EXPECT_EQ(t.to_tai(posix_instant{0, 0}).error(), errc::out_of_range);
    EXPECT_EQ(t.to_utc(posix_instant{0, 0}).value(), (utc_instant{0, 0}));
    EXPECT_EQ(t.to_utc(posix_instant{-1'000'000'000, 0}).value(), (utc_instant{-1'000'000'000, 0}));
}

TEST(leap_table, create_validates_entries)
{
    constexpr std::array<leap_entry, 2> ok{{{86'400, 10}, {172'800, 11}}};
    EXPECT_TRUE(leap_table::create(ok, 0, 200'000).has_value());
    EXPECT_EQ(leap_table::create({}, 0, 1).error(), errc::invalid_argument);
    EXPECT_EQ(leap_table::create(ok, 0, 172'800).error(),
              errc::invalid_argument); // expires too early
    EXPECT_EQ(leap_table::create(ok, 300'000, 200'000).error(),
              errc::invalid_argument); // updated > expires
    constexpr std::array<leap_entry, 2> jump{{{86'400, 10}, {172'800, 12}}};
    EXPECT_EQ(leap_table::create(jump, 0, 200'000).error(), errc::invalid_argument);
    constexpr std::array<leap_entry, 2> unordered{{{172'800, 10}, {86'400, 11}}};
    EXPECT_EQ(leap_table::create(unordered, 0, 200'000).error(), errc::invalid_argument);
    constexpr std::array<leap_entry, 1> not_midnight{{{86'401, 10}}};
    EXPECT_EQ(leap_table::create(not_midnight, 0, 200'000).error(), errc::invalid_argument);
}

TEST(leap_table, negative_leap_second_skips_2359_59)
{
    // Synthetic: TAI-UTC 10 from day 1, 9 from day 3 (23:59:59 of day 2 does not exist).
    constexpr int64_t d = k_seconds_per_day;
    constexpr std::array<leap_entry, 2> e{{{d, 10}, {3 * d, 9}}};
    const leap_table t = leap_table::create(e, 0, 10 * d).value();
    EXPECT_EQ(t.to_utc(posix_instant{3 * d - 1, 0}).error(), errc::out_of_range);
    const utc_instant before = t.to_utc(posix_instant{3 * d - 2, 0}).value();
    const utc_instant after = t.to_utc(posix_instant{3 * d, 0}).value();
    EXPECT_EQ(after.seconds - before.seconds, 1);
    EXPECT_EQ(t.to_posix(after).value().seconds, 3 * d);
    EXPECT_EQ(t.to_posix(before).value().seconds, 3 * d - 2);
    EXPECT_EQ(t.leap_at_end_of_day(posix_instant{2 * d + 5, 0}).value(), leap_indicator::remove);
    EXPECT_EQ(t.to_utc(civil_time{1970, 1, 3, 23, 59, 60, 0}).error(), errc::out_of_range);
    // TAI is continuous across it.
    EXPECT_EQ(t.to_tai(after).value().seconds - t.to_tai(before).value().seconds, 1);
}

TEST(leap_table, extreme_inputs_do_not_overflow)
{
    const leap_table t = default_leap_table();
    EXPECT_EQ(t.to_posix(utc_instant{std::numeric_limits<int64_t>::max(), 0}).error(), errc::stale);
    EXPECT_EQ(t.to_posix(utc_instant{std::numeric_limits<int64_t>::min(), 0}).value().seconds,
              std::numeric_limits<int64_t>::min());
    EXPECT_EQ(t.to_utc(tai_instant{std::numeric_limits<int64_t>::min(), 0}).error(),
              errc::overflow);
    EXPECT_EQ(t.to_utc(posix_instant{std::numeric_limits<int64_t>::max(), 0}).error(), errc::stale);
    EXPECT_EQ(t.to_utc(posix_instant{std::numeric_limits<int64_t>::min(), 0}).value().seconds,
              std::numeric_limits<int64_t>::min());
    // Regression (fuzz): instants far before the table round-trip in both directions.
    for (const int64_t s :
         {int64_t{-7'600'000'000'000'000'000}, std::numeric_limits<int64_t>::min() + 1})
    {
        const utc_instant u = t.to_utc(posix_instant{s, 1}).value();
        EXPECT_EQ(t.to_posix(u).value(), (posix_instant{s, 1}));
        EXPECT_TRUE(t.to_civil(u).has_value());
    }
}

} // namespace
} // namespace chronos::calendar
