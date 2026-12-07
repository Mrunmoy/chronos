// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/timestamp.hpp"

#include <gtest/gtest.h>

namespace chronos::ntp
{
namespace
{

struct ntp_time_vector
{
    int64_t unix_ns;
    uint64_t ntp_raw;
    int32_t era;
    uint32_t era_offset;
    uint64_t date_fraction;
};

struct ntp_pivot_vector
{
    uint64_t ntp_raw;
    int64_t pivot_s;
    int64_t unix_ns;
};

#include "ntp_time_vectors.inc"

realtime_time rt(int64_t ns)
{
    return realtime_time{nanoseconds{ns}};
}

TEST(ntp_timestamp, encodes_against_independent_reference)
{
    for (const auto& v : k_ntp_time_vectors)
    {
        EXPECT_EQ(from_realtime(rt(v.unix_ns)).raw, v.ntp_raw) << v.unix_ns;
        const date128 d = to_date(rt(v.unix_ns));
        EXPECT_EQ(d.era, v.era) << v.unix_ns;
        EXPECT_EQ(d.offset, v.era_offset) << v.unix_ns;
        EXPECT_EQ(d.fraction, v.date_fraction) << v.unix_ns;
    }
}

TEST(ntp_timestamp, decodes_against_independent_reference)
{
    for (const auto& v : k_ntp_pivot_vectors)
    {
        const result<realtime_time> r = to_realtime(timestamp64{v.ntp_raw}, era_pivot{v.pivot_s});
        ASSERT_TRUE(r) << std::hex << v.ntp_raw;
        EXPECT_EQ(r.value().time_since_epoch().count(), v.unix_ns) << std::hex << v.ntp_raw;
    }
}

TEST(ntp_timestamp, date_round_trips_exactly_across_eras_and_before_1970)
{
    for (const auto& v : k_ntp_time_vectors)
    {
        const result<realtime_time> back = from_date(to_date(rt(v.unix_ns)));
        ASSERT_TRUE(back);
        EXPECT_EQ(back.value().time_since_epoch().count(), v.unix_ns);
    }
}

TEST(ntp_timestamp, timestamp_round_trips_with_a_pivot_below_the_instant)
{
    for (const auto& v : k_ntp_time_vectors)
    {
        // Any pivot within the 2^32 s window just below the instant recovers it exactly.
        const int64_t s = (v.unix_ns >= 0) ? v.unix_ns / k_ns_per_s
                                           : -((-(v.unix_ns + 1)) / k_ns_per_s) - 1;
        for (const int64_t back : {int64_t{0}, int64_t{1}, int64_t{86'400},
                                   k_era_seconds - 1})
        {
            const era_pivot pivot{s - back};
            if (pivot.unix_seconds < -4'900'000'000LL)
            {
                continue; // outside the supported pivot range (checked separately)
            }
            const result<realtime_time> r = to_realtime(from_realtime(rt(v.unix_ns)), pivot);
            ASSERT_TRUE(r);
            EXPECT_EQ(r.value().time_since_epoch().count(), v.unix_ns) << v.unix_ns << " " << back;
        }
    }
}

TEST(ntp_timestamp, handles_the_2036_rollover)
{
    // 2036-02-07T06:28:15Z is the last second of era 0; the next second has NTP seconds 0.
    const realtime_time last = rt(2'085'978'495LL * k_ns_per_s);
    const realtime_time first = rt(2'085'978'496LL * k_ns_per_s);
    EXPECT_EQ(from_realtime(last).seconds(), 0xFFFF'FFFFU);
    EXPECT_EQ(from_realtime(first).seconds(), 0U);
    EXPECT_EQ(to_date(first).era, 1);
    EXPECT_EQ(to_realtime(from_realtime(first), k_default_era_pivot).value(), first);
    EXPECT_EQ(to_realtime(from_realtime(last), k_default_era_pivot).value(), last);
    // Differences across the boundary are exact.
    EXPECT_EQ(difference(from_realtime(first), from_realtime(last)), seconds{1});
    EXPECT_EQ(difference(from_realtime(last), from_realtime(first)), seconds{-1});
}

TEST(ntp_timestamp, default_pivot_window_starts_2024)
{
    const realtime_time t2024 = rt(1'704'067'200LL * k_ns_per_s);
    EXPECT_EQ(to_realtime(from_realtime(t2024), k_default_era_pivot).value(), t2024);
    // One nanosecond earlier wraps to the far end of the window (2160).
    const realtime_time before = rt(1'704'067'200LL * k_ns_per_s - 1'000'000'000);
    EXPECT_EQ(to_realtime(from_realtime(before), k_default_era_pivot).value(),
              before + seconds{k_era_seconds});
}

TEST(ntp_timestamp, centred_pivot_covers_68_years_either_side)
{
    const realtime_time now = rt(1'800'000'000LL * k_ns_per_s);
    const era_pivot p = era_pivot::centred_on(now);
    const realtime_time past = now - seconds{(int64_t{1} << 31) - 10};
    const realtime_time future = now + seconds{(int64_t{1} << 31) - 10};
    EXPECT_EQ(to_realtime(from_realtime(past), p).value(), past);
    EXPECT_EQ(to_realtime(from_realtime(future), p).value(), future);
}

TEST(ntp_timestamp, fraction_conversion_round_trips_every_nanosecond_class)
{
    for (uint32_t ns = 0; ns < 1'000'000'000U; ns += 999'983U)
    {
        EXPECT_EQ(fraction_to_ns(ns_to_fraction(ns)), ns);
    }
    EXPECT_EQ(fraction_to_ns(ns_to_fraction(999'999'999U)), 999'999'999U);
    EXPECT_EQ(fraction_to_ns(0xFFFF'FFFFU), 1'000'000'000U); // carries into the next second
}

TEST(ntp_timestamp, difference_and_add_are_inverse)
{
    const timestamp64 base = from_realtime(rt(1'790'000'000LL * k_ns_per_s + 123));
    for (const int64_t d : {int64_t{0}, int64_t{1}, int64_t{-1}, int64_t{999'999'999},
                            int64_t{-5'000'000'001}, int64_t{86'400} * k_ns_per_s,
                            -(int64_t{1} << 31) * k_ns_per_s + 7})
    {
        EXPECT_EQ(difference(add(base, nanoseconds{d}), base).count(), d) << d;
    }
}

TEST(ntp_timestamp, short_format_rounds_error_bounds_up)
{
    EXPECT_EQ(short_format{0x0001'0000}.to_ns(), seconds{1});
    EXPECT_EQ(short_format::from_ns_ceil(seconds{1}).raw, 0x0001'0000U);
    EXPECT_EQ(short_format::from_ns_ceil(nanoseconds{1}).raw, 1U);
    EXPECT_GE(short_format::from_ns_ceil(nanoseconds{123'456'789}).to_ns().count(), 123'456'789);
    EXPECT_EQ(short_format::from_ns_ceil(nanoseconds{-5}).raw, 0U);
    EXPECT_EQ(short_format::from_ns_ceil(seconds{100'000}).raw, UINT32_MAX);
}

TEST(ntp_timestamp, log2_exponents)
{
    EXPECT_EQ(log2_to_ns(0), seconds{1});
    EXPECT_EQ(log2_to_ns(6), seconds{64});
    EXPECT_EQ(log2_to_ns(-1), milliseconds{500});
    EXPECT_EQ(log2_to_ns(-20).count(), 954); // ceil(1e9 / 2^20)
    EXPECT_EQ(log2_to_ns(-100).count(), 1);
    // Fuzz finding: a hostile precision byte must saturate, not overflow.
    EXPECT_EQ(log2_to_ns(33), seconds{int64_t{1} << 33});
    EXPECT_EQ(log2_to_ns(39), seconds{int64_t{1} << 33});
    EXPECT_EQ(log2_to_ns(127), seconds{int64_t{1} << 33});
}

TEST(ntp_timestamp, out_of_range_pivots_and_dates_are_reported)
{
    EXPECT_EQ(to_realtime(timestamp64{1}, era_pivot{INT64_MAX / 2}).error(), errc::overflow);
    EXPECT_EQ(from_date(date128{100, 0, 0}).error(), errc::overflow);
}

} // namespace
} // namespace chronos::ntp
