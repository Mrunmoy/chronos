// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/correlator.hpp"
#include "chronos/ptp/delay.hpp"

#include <gtest/gtest.h>

#include <cstdlib>

namespace chronos::ptp
{
namespace
{

struct e2e_vector
{
    int64_t t1;
    int64_t c_sync;
    int64_t t2;
    int64_t t3;
    int64_t t4;
    int64_t c_resp;
    int64_t delay;
    int64_t master_at_t2;
};

struct p2p_vector
{
    int64_t t1;
    int64_t t2;
    int64_t t3;
    int64_t t4;
    int64_t c;
    int64_t delay;
};

#include "vectors/ptp_delay_vectors.inc"

local_timestamp lt(int64_t ns, int64_t unc = 0)
{
    return local_timestamp{monotonic_time{nanoseconds{ns}}, nanoseconds{unc}};
}

TEST(ptp_delay, e2e_matches_exact_rational_reference)
{
    for (const auto& v : k_e2e_vectors)
    {
        const sync_sample s{nanoseconds{v.t1}, time_interval{v.c_sync}, lt(v.t2), 0};
        const auto d = e2e_path_delay(s, lt(v.t3), nanoseconds{v.t4}, time_interval{v.c_resp}, 0);
        ASSERT_TRUE(d.has_value());
        EXPECT_LE(std::llabs(d.value().mean.count() - v.delay), 1) << v.t1;
        EXPECT_EQ(d.value().uncertainty, nanoseconds{0});
        const auto m = master_time_at_receive(s, d.value(), nanoseconds{0});
        ASSERT_TRUE(m.has_value());
        EXPECT_LE(std::llabs(m.value().master.count() - v.master_at_t2), 1);
        EXPECT_EQ(m.value().local, monotonic_time{nanoseconds{v.t2}});
    }
}

TEST(ptp_delay, p2p_matches_exact_rational_reference)
{
    for (const auto& v : k_p2p_vectors)
    {
        const auto d = peer_link_delay(lt(v.t1), nanoseconds{v.t2}, nanoseconds{v.t3}, lt(v.t4),
                                       time_interval{v.c}, 0);
        ASSERT_TRUE(d.has_value());
        EXPECT_LE(std::llabs(d.value().mean.count() - v.delay), 1);
    }
}

TEST(ptp_delay, worked_example_with_corrections)
{
    // Master time = local time + 1000 ns offset? Use: true offset local-master = +500 ns,
    // one-way delay 2000 ns each way, Sync residence 300 ns, Delay_Resp correction 100 ns.
    const int64_t t1 = 1'000'000'000;
    const int64_t c1 = 300;
    const int64_t t2 = t1 + c1 + 2000 + 500;  // local
    const int64_t t3 = t2 + 10'000;           // local
    const int64_t c3 = 100;
    const int64_t t4 = t3 - 500 + 2000 + c3;  // master timescale, residence added in flight
    const sync_sample s{nanoseconds{t1}, time_interval::from_ns(nanoseconds{c1}), lt(t2, 40), 1};
    const auto d = e2e_path_delay(s, lt(t3, 60), nanoseconds{t4}, time_interval::from_ns(nanoseconds{c3}),
                                  100'000); // 100 ppm over 10 us = 1 ns -> 1/2 rounded up
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d.value().mean, nanoseconds{2000});
    EXPECT_EQ(d.value().uncertainty, nanoseconds{50 + 1});
    const auto m = master_time_at_receive(s, d.value(), nanoseconds{-1});
    ASSERT_TRUE(m.has_value());
    // offset = t2 - t1c - delay = 500
    EXPECT_EQ(t2 - m.value().master.count(), 500);
    // uncertainty = rx 40 + delay 51 + asymmetry bound (= mean delay 2000)
    EXPECT_EQ(m.value().uncertainty, nanoseconds{40 + 51 + 2000});
    const auto m2 = master_time_at_receive(s, d.value(), nanoseconds{10});
    EXPECT_EQ(m2.value().uncertainty, nanoseconds{40 + 51 + 10});
}

TEST(ptp_delay, negative_delay_clamped_within_uncertainty_else_rejected)
{
    const sync_sample s{nanoseconds{1000}, {}, lt(1000, 10), 0};
    // twice = (t4 - t1) - (t3 - t2) = (1000+... ) choose delay = -5 -> within 10.
    auto d = e2e_path_delay(s, lt(2000, 10), nanoseconds{1990}, {}, 0);
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d.value().mean, nanoseconds{0});
    d = e2e_path_delay(s, lt(2000, 10), nanoseconds{1900}, {}, 0);
    EXPECT_EQ(d.error(), errc::rejected);
}

TEST(ptp_delay, too_big_correction_and_overflow_are_errors)
{
    const sync_sample s{nanoseconds{1000}, time_interval{time_interval::k_too_big}, lt(1000), 0};
    EXPECT_EQ(e2e_path_delay(s, lt(2000), nanoseconds{3000}, {}, 0).error(), errc::out_of_range);
    EXPECT_EQ(master_time_at_receive(s, path_delay{}, nanoseconds{0}).error(), errc::out_of_range);
    const sync_sample big{nanoseconds{INT64_MAX - 5}, {}, lt(INT64_MIN + 5), 0};
    EXPECT_EQ(e2e_path_delay(big, lt(0), nanoseconds{0}, {}, 0).error(), errc::overflow);
    EXPECT_EQ(scale_by_ppb(nanoseconds::max(), 4'000'000'000U), nanoseconds::max());
    EXPECT_EQ(scale_by_ppb(nanoseconds{-1'000'000'000}, 7), nanoseconds{7});
    EXPECT_EQ(scale_by_ppb(nanoseconds{1}, 1), nanoseconds{1}); // rounds up
}

TEST(ptp_delay, median_filter)
{
    delay_median_filter f(3);
    EXPECT_TRUE(f.empty());
    f.push({nanoseconds{100}, nanoseconds{1}});
    EXPECT_EQ(f.value().mean, nanoseconds{100});
    f.push({nanoseconds{300}, nanoseconds{3}});
    EXPECT_EQ(f.value().mean, nanoseconds{200});
    EXPECT_EQ(f.value().uncertainty, nanoseconds{3});
    f.push({nanoseconds{5000}, nanoseconds{5}}); // outlier
    EXPECT_EQ(f.value().mean, nanoseconds{300});
    f.push({nanoseconds{200}, nanoseconds{2}}); // evicts 100
    EXPECT_EQ(f.value().mean, nanoseconds{300});
    f.reset();
    EXPECT_TRUE(f.empty());
    EXPECT_EQ(delay_median_filter(0).length(), 1U);
    EXPECT_EQ(delay_median_filter(99).length(), delay_median_filter::k_capacity);
}

message pdelay_msg(message_type t, uint16_t seq, const port_identity& requester,
                   const port_identity& responder, int64_t ts_ns, bool two_step, int64_t corr = 0)
{
    message m;
    m.hdr.type = t;
    m.hdr.sequence_id = seq;
    m.hdr.source = responder;
    m.hdr.correction = time_interval{corr};
    if (two_step)
    {
        m.hdr.flags = flag::two_step;
    }
    m.port = requester;
    m.timestamp = ptp_timestamp::from_ns(nanoseconds{ts_ns}).value();
    return m;
}

TEST(ptp_peer_delay, two_step_any_order_and_matching)
{
    const port_identity me{clock_identity{{1, 1, 1, 1, 1, 1, 1, 1}}, 1};
    const port_identity peer{clock_identity{{2, 2, 2, 2, 2, 2, 2, 2}}, 1};
    const port_identity other{clock_identity{{3, 3, 3, 3, 3, 3, 3, 3}}, 1};
    peer_delay_initiator p(me);
    const uint16_t seq = p.begin_request();
    using st = peer_delay_initiator::status;
    EXPECT_EQ(p.on_request_sent(seq, lt(1'000)), st::pending);
    // Follow-up first (reordering), then response.
    EXPECT_EQ(p.on_response_follow_up(pdelay_msg(message_type::pdelay_resp_follow_up, seq, me, peer,
                                                 5'000'000'600, false, 65536 * 10)),
              st::pending);
    // Wrong requester / wrong sequence are ignored.
    EXPECT_EQ(p.on_response(pdelay_msg(message_type::pdelay_resp, seq, other, peer, 5'000'000'000, true),
                            lt(2'000)),
              st::ignored);
    EXPECT_EQ(p.on_response(pdelay_msg(message_type::pdelay_resp, uint16_t(seq + 1), me, peer,
                                       5'000'000'000, true),
                            lt(2'000)),
              st::ignored);
    EXPECT_EQ(p.on_response(pdelay_msg(message_type::pdelay_resp, seq, me, peer, 5'000'000'000, true,
                                       65536 * 20),
                            lt(2'000)),
              st::complete);
    // (t4 - t1) - (t3 - t2) - c = 1000 - 600 - 30 = 370 -> 185
    const auto d = p.take(0);
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d.value().mean, nanoseconds{185});
    EXPECT_EQ(p.take(0).error(), errc::invalid_state);
    EXPECT_FALSE(p.outstanding());
}

TEST(ptp_peer_delay, one_step_and_multiple_responders)
{
    const port_identity me{clock_identity{{1, 1, 1, 1, 1, 1, 1, 1}}, 1};
    const port_identity peer{clock_identity{{2, 2, 2, 2, 2, 2, 2, 2}}, 1};
    const port_identity peer2{clock_identity{{4, 4, 4, 4, 4, 4, 4, 4}}, 1};
    peer_delay_initiator p(me);
    using st = peer_delay_initiator::status;
    uint16_t seq = p.begin_request();
    EXPECT_EQ(p.on_response(pdelay_msg(message_type::pdelay_resp, seq, me, peer, 0, false, 65536 * 400),
                            lt(11'000)),
              st::pending); // t1 not yet known
    EXPECT_EQ(p.on_response(pdelay_msg(message_type::pdelay_resp, seq, me, peer2, 0, false), lt(11'000)),
              st::multiple_responders);
    EXPECT_EQ(p.on_request_sent(seq, lt(10'000)), st::complete);
    EXPECT_EQ(p.take(0).value().mean, nanoseconds{300}); // (1000 - 400) / 2

    // A follow-up from a different responder than the response is not matched.
    seq = p.begin_request();
    EXPECT_EQ(p.on_request_sent(seq, lt(0)), st::pending);
    EXPECT_EQ(p.on_response(pdelay_msg(message_type::pdelay_resp, seq, me, peer, 1000, true), lt(100)),
              st::pending);
    EXPECT_EQ(p.on_response_follow_up(
                  pdelay_msg(message_type::pdelay_resp_follow_up, seq, me, peer2, 1010, false)),
              st::ignored);
    // A new request abandons the old one.
    const uint16_t next = p.begin_request();
    EXPECT_NE(next, seq);
    EXPECT_EQ(p.on_response_follow_up(
                  pdelay_msg(message_type::pdelay_resp_follow_up, seq, me, peer, 1010, false)),
              st::ignored);
}

// ── correlator ──────────────────────────────────────────────────

TEST(ptp_correlator, maps_with_rate_and_reports_uncertainty)
{
    linear_correlator::config cfg;
    cfg.hw_clock = 3;
    cfg.rate_tolerance_ppb = 0;
    cfg.max_extrapolation = nanoseconds{2'000'000'000};
    linear_correlator c(cfg);
    EXPECT_EQ(c.to_monotonic(3, nanoseconds{0}).error(), errc::unavailable);

    // Hardware clock runs 50 ppm slow relative to monotonic: 1 s of hw = 1.00005 s local.
    const int64_t hw0 = 7'000'000'000;
    const int64_t m0 = 100'000'000'000;
    ASSERT_EQ(c.add_sample({nanoseconds{hw0}, monotonic_time{nanoseconds{m0 - 10}},
                            monotonic_time{nanoseconds{m0 + 10}}}),
              errc::ok);
    // Single sample: identity rate, uncertainty = half width.
    auto r = c.to_monotonic(3, nanoseconds{hw0 + 1000});
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r.value().time, monotonic_time{nanoseconds{m0 + 1000}});
    EXPECT_EQ(r.value().uncertainty, nanoseconds{10});

    ASSERT_EQ(c.add_sample({nanoseconds{hw0 + 1'000'000'000},
                            monotonic_time{nanoseconds{m0 + 1'000'050'000 - 10}},
                            monotonic_time{nanoseconds{m0 + 1'000'050'000 + 10}}}),
              errc::ok);
    EXPECT_EQ(c.rate().ppb(), 50'000);
    r = c.to_monotonic(3, nanoseconds{hw0 + 1'500'000'000});
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r.value().time, monotonic_time{nanoseconds{m0 + 1'500'075'000}});
    // half width 10 + 0.5 s * (20 ns / 1 s = 20 ppb) = 10 + 10
    EXPECT_EQ(r.value().uncertainty, nanoseconds{20});

    EXPECT_EQ(c.to_monotonic(2, nanoseconds{hw0}).error(), errc::unavailable);
    EXPECT_EQ(c.to_monotonic(3, nanoseconds{hw0 + 4'000'000'000}).error(), errc::stale);
    // Hardware clock stepped backwards: history restarts.
    EXPECT_EQ(c.add_sample({nanoseconds{5}, monotonic_time{nanoseconds{m0 + 2'000'000'000}},
                            monotonic_time{nanoseconds{m0 + 2'000'000'000}}}),
              errc::stale);
    EXPECT_EQ(c.rate().scaled_ppb, 0);
    EXPECT_EQ(c.add_sample({nanoseconds{6}, monotonic_time{nanoseconds{2}}, monotonic_time{nanoseconds{1}}}),
              errc::invalid_argument);
}

TEST(ptp_correlator, tolerance_term_grows_with_distance)
{
    linear_correlator::config cfg;
    cfg.rate_tolerance_ppb = 1000;
    cfg.sample_uncertainty = nanoseconds{5};
    linear_correlator c(cfg);
    ASSERT_EQ(c.add_sample({nanoseconds{0}, monotonic_time{nanoseconds{1000}}, monotonic_time{nanoseconds{1000}}}),
              errc::ok);
    const auto r = c.to_monotonic(0, nanoseconds{-100'000'000});
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r.value().time, monotonic_time{nanoseconds{1000 - 100'000'000}});
    EXPECT_EQ(r.value().uncertainty, nanoseconds{5 + 100}); // 0.1 s * 1000 ppb
}

} // namespace
} // namespace chronos::ptp
