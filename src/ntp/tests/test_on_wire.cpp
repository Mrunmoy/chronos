// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/on_wire.hpp"

#include <gtest/gtest.h>

namespace chronos::ntp
{
namespace
{

constexpr int64_t k_2026 = 1'767'225'600; // 2026-01-01T00:00:00Z

realtime_time utc(int64_t s, int64_t ns = 0)
{
    return realtime_time{seconds{s} + nanoseconds{ns}};
}

header good_response(realtime_time t2, realtime_time t3)
{
    header h;
    h.mode = mode::server;
    h.stratum = 2;
    h.precision = -20;
    h.root_delay = short_format::from_ns_ceil(milliseconds{8});
    h.root_dispersion = short_format::from_ns_ceil(milliseconds{3});
    h.reference = from_realtime(t2 - seconds{30});
    h.receive = from_realtime(t2);
    h.transmit = from_realtime(t3);
    return h;
}

exchange make_exchange(nanoseconds rtt)
{
    exchange x;
    x.t1 = monotonic_time{seconds{500}};
    x.t4 = x.t1 + rtt;
    x.local_precision = -20;
    return x;
}

TEST(ntp_on_wire, four_timestamp_offset_and_delay)
{
    // Server receives 4 ms after T1 in true time, holds 1 ms; local RTT 20 ms.
    const header h = good_response(utc(k_2026, 4'000'000), utc(k_2026, 5'000'000));
    response_status why{};
    const result<sample> s = compute_sample(h, make_exchange(milliseconds{20}), why);
    ASSERT_TRUE(s);
    EXPECT_EQ(why, response_status::accepted);
    EXPECT_EQ(s.value().delay, milliseconds{19});
    EXPECT_EQ(s.value().local, monotonic_time{seconds{500} + milliseconds{10}});
    // Server time at the local midpoint: T2 + (T3 - T2) / 2 (rounded to the 2^-32 s wire grid).
    EXPECT_NEAR(static_cast<double>(s.value().reference.time_since_epoch().count()),
                static_cast<double>(nanoseconds{seconds{k_2026} + microseconds{4500}}.count()), 1.0);
    EXPECT_EQ(s.value().stratum, 2);
    EXPECT_GE(s.value().root_delay, milliseconds{8});
    // epsilon_0 = 2^-20 + 2^-20 + 15e-6 * 20 ms
    EXPECT_EQ(s.value().dispersion, nanoseconds{954 + 954 + 300});
}

TEST(ntp_on_wire, classic_offset_formula_agrees)
{
    // theta = ((T2 - T1) + (T3 - T4)) / 2 with T1/T4 on a realtime line offset by 'off'.
    const nanoseconds off = milliseconds{-250};
    const monotonic_time t1{seconds{77}};
    const monotonic_time t4 = t1 + milliseconds{30};
    const realtime_time base = utc(k_2026);
    const realtime_time r1 = base;                        // local realtime at T1
    const realtime_time t2 = r1 - off + milliseconds{12}; // true server time
    const realtime_time t3 = t2 + milliseconds{2};
    exchange x;
    x.t1 = t1;
    x.t4 = t4;
    response_status why{};
    const result<sample> s = compute_sample(good_response(t2, t3), x, why);
    ASSERT_TRUE(s);
    const realtime_time r4 = r1 + milliseconds{30};
    const nanoseconds classic = ((t2 - r1) + (t3 - r4)) / 2;
    // Offset of the sample relative to the local realtime line through (t1, r1).
    const nanoseconds ours =
        s.value().reference - (r1 + (s.value().local - t1));
    EXPECT_LE(std::abs((ours - classic).count()), 2);
}

TEST(ntp_on_wire, negative_delay_is_clamped_to_precision)
{
    const header h = good_response(utc(k_2026), utc(k_2026, 25'000'000));
    response_status why{};
    const result<sample> s = compute_sample(h, make_exchange(milliseconds{20}), why);
    ASSERT_TRUE(s);
    EXPECT_EQ(s.value().delay, log2_to_ns(-20));
}

TEST(ntp_on_wire, rejects_unsynchronised_servers)
{
    for (const uint8_t stratum : {uint8_t{0}, uint8_t{16}, uint8_t{200}})
    {
        header h = good_response(utc(k_2026), utc(k_2026, 1000));
        h.stratum = stratum;
        response_status why{};
        EXPECT_FALSE(compute_sample(h, make_exchange(milliseconds{1}), why));
        EXPECT_EQ(why, response_status::unsynchronised);
    }
    header h = good_response(utc(k_2026), utc(k_2026, 1000));
    h.leap = leap_indicator::unknown;
    response_status why{};
    EXPECT_FALSE(compute_sample(h, make_exchange(milliseconds{1}), why));
    EXPECT_EQ(why, response_status::unsynchronised);
}

TEST(ntp_on_wire, rejects_bad_header_values)
{
    header h = good_response(utc(k_2026), utc(k_2026, 1000));
    h.root_dispersion = short_format::from_ns_ceil(seconds{16});
    response_status why{};
    EXPECT_FALSE(compute_sample(h, make_exchange(milliseconds{1}), why));
    EXPECT_EQ(why, response_status::bad_header);

    h = good_response(utc(k_2026), utc(k_2026, 1000));
    h.root_delay = short_format::from_ns_ceil(seconds{20});
    h.root_dispersion = short_format::from_ns_ceil(seconds{7});
    EXPECT_FALSE(compute_sample(h, make_exchange(milliseconds{1}), why));
    EXPECT_EQ(why, response_status::bad_header);

    h = good_response(utc(k_2026), utc(k_2026, 1000));
    h.reference = from_realtime(utc(k_2026 + 5));
    EXPECT_FALSE(compute_sample(h, make_exchange(milliseconds{1}), why));
    EXPECT_EQ(why, response_status::bad_header);
}

TEST(ntp_on_wire, rejects_inconsistent_timestamps)
{
    response_status why{};
    // T3 before T2.
    EXPECT_FALSE(compute_sample(good_response(utc(k_2026, 5), utc(k_2026)),
                                make_exchange(milliseconds{1}), why));
    EXPECT_EQ(why, response_status::bad_timestamps);
    // T4 before T1.
    EXPECT_FALSE(compute_sample(good_response(utc(k_2026), utc(k_2026, 5)),
                                make_exchange(milliseconds{-1}), why));
    EXPECT_EQ(why, response_status::bad_timestamps);
    // Server holding the request far longer than the round trip.
    EXPECT_FALSE(compute_sample(good_response(utc(k_2026), utc(k_2026 + 60)),
                                make_exchange(milliseconds{1}), why));
    EXPECT_EQ(why, response_status::bad_timestamps);
    // Zero receive timestamp.
    header h = good_response(utc(k_2026), utc(k_2026, 5));
    h.receive = timestamp64{};
    EXPECT_FALSE(compute_sample(h, make_exchange(milliseconds{1}), why));
    EXPECT_EQ(why, response_status::bad_timestamps);
}

TEST(ntp_on_wire, server_in_era_one_is_decoded_with_the_default_pivot)
{
    const realtime_time t2 = utc(2'085'978'496 + 1000); // 2036 after the rollover
    response_status why{};
    const result<sample> s =
        compute_sample(good_response(t2, t2 + milliseconds{1}), make_exchange(milliseconds{4}), why);
    ASSERT_TRUE(s);
    EXPECT_NEAR(static_cast<double>(s.value().reference.time_since_epoch().count()),
                static_cast<double>((t2 + microseconds{500}).time_since_epoch().count()), 1.0);
}

TEST(ntp_on_wire, phi_growth_rounds_up)
{
    EXPECT_EQ(phi_growth(seconds{1}), microseconds{15});
    EXPECT_EQ(phi_growth(nanoseconds{1}), nanoseconds{1});
    EXPECT_EQ(phi_growth(nanoseconds{-5}), nanoseconds{0});
    EXPECT_EQ(phi_growth(seconds{86'400}).count(), 1'296'000'000);
}

} // namespace
} // namespace chronos::ntp
