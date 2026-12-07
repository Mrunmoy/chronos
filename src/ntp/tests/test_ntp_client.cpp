// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/ntp_client.hpp"

#include "ntp_test_support.hpp"

#include <gtest/gtest.h>

#include <cstdlib>

namespace chronos::ntp
{
namespace
{

using namespace test;

constexpr int64_t k_2026 = 1'767'225'600;
constexpr sync::reference_id k_system = 100;

sync::endpoint server_address(uint8_t i)
{
    return sync::endpoint::ipv4(192, 0, 2, static_cast<uint8_t>(10 + i), k_port);
}

class ntp_fixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        clock.realtime_offset = seconds{k_2026} - seconds{1000};
    }

    /// Configure one server per entry of @p offsets_ms (server clock minus true local realtime).
    void start(std::vector<int64_t> offsets_ms, bool burst = true, size_t min_candidates = 1)
    {
        offsets = std::move(offsets_ms);
        std::vector<server_config> cfgs(offsets.size());
        for (size_t i = 0; i < cfgs.size(); ++i)
        {
            cfgs[i].address = server_address(static_cast<uint8_t>(i));
            cfgs[i].id = static_cast<sync::reference_id>(i + 1U);
            cfgs[i].initial_burst = burst;
        }
        ntp_client_options opts;
        opts.system_id = k_system;
        opts.selection.min_candidates = min_candidates;
        ASSERT_EQ(client.configure(cfgs, opts), errc::ok);
        ASSERT_EQ(client.attach(transport), errc::ok);
    }

    /// Run service(), answer every request sent (unless @p silent), advance to the next deadline.
    void step(nanoseconds rtt = milliseconds{20}, std::vector<bool> silent = {})
    {
        const size_t before = transport.sends.size();
        const monotonic_time next = client.service();
        ASSERT_NE(next, monotonic_time::max());
        const monotonic_time t1 = clock.mono;
        std::vector<std::pair<sync::endpoint, std::vector<uint8_t>>> replies;
        for (size_t k = before; k < transport.sends.size(); ++k)
        {
            const auto& s = transport.sends[k];
            const size_t i = static_cast<size_t>(s.destination.address[3]) - 10U;
            if (i < silent.size() && silent[i])
            {
                continue;
            }
            response_spec spec;
            const nanoseconds off = milliseconds{offsets[i]};
            spec.t2 = clock.to_realtime(t1 + rtt / 2 - microseconds{50}) + off;
            spec.t3 = clock.to_realtime(t1 + rtt / 2 + microseconds{50}) + off;
            replies.emplace_back(s.destination, make_response(s.payload, spec));
        }
        clock.advance(rtt);
        for (const auto& r : replies)
        {
            transport.deliver(r.first, r.second);
        }
        const monotonic_time due = client.service();
        if (due > clock.mono && due != monotonic_time::max())
        {
            clock.mono = due;
        }
    }

    [[nodiscard]] int64_t error_vs_true(const sync::time_observation& o, int64_t true_ms) const
    {
        return (o.reference - (clock.to_realtime(o.local) + milliseconds{true_ms})).count();
    }

    manual_clock clock;
    test_random rng;
    recording_sink sink;
    fake_transport transport;
    ntp_client<4> client{clock, rng, sink};
    std::vector<int64_t> offsets;
};

TEST_F(ntp_fixture, three_agreeing_servers_yield_combined_observations)
{
    start({36, 37, 38});
    for (int i = 0; i < 12; ++i)
    {
        step();
    }
    ASSERT_FALSE(sink.observations.empty());
    EXPECT_TRUE(client.system().synchronised);
    EXPECT_EQ(client.system().survivors, 3U);
    EXPECT_EQ(sink.last_status(k_system), sync::reference_status::reachable);
    for (uint8_t i = 1; i <= 3; ++i)
    {
        EXPECT_EQ(sink.last_status(i), sync::reference_status::reachable);
    }
    const sync::time_observation& o = sink.observations.back();
    EXPECT_EQ(o.source, k_system);
    EXPECT_EQ(o.kind, sync::reference_kind::ntp);
    EXPECT_EQ(o.stratum, 2);
    EXPECT_EQ(o.leap, leap_indicator::none);
    // Combined offset lies within the survivors' spread; the uncertainty covers the truth.
    EXPECT_LE(std::abs(error_vs_true(o, 37)), 1'000'000);
    EXPECT_GE(o.uncertainty.count(), std::abs(error_vs_true(o, 37)));
    EXPECT_GE(o.uncertainty, microseconds{9'950});
    EXPECT_GE(o.root_error, milliseconds{25});
    EXPECT_EQ(client.system().stratum, 3);
    for (size_t k = 1; k < sink.observations.size(); ++k)
    {
        EXPECT_GT(sink.observations[k].local, sink.observations[k - 1].local);
    }
}

TEST_F(ntp_fixture, falseticker_is_excluded)
{
    start({37, 38, 900, 36});
    for (int i = 0; i < 12; ++i)
    {
        step();
    }
    ASSERT_FALSE(sink.observations.empty());
    EXPECT_TRUE(client.system().synchronised);
    EXPECT_NE(client.system().system_association, 2U);
    EXPECT_LE(std::abs(error_vs_true(sink.observations.back(), 37)), 1'000'000);
    for (const sync::time_observation& o : sink.observations)
    {
        EXPECT_LE(std::abs(error_vs_true(o, 37)), 2'000'000);
    }
}

TEST_F(ntp_fixture, no_majority_means_unsynchronised)
{
    // 3 s apart: no fit root distance (<= MAXDIST + PHI * poll) can make the intervals overlap.
    // With CMIN = 1 (RFC 5905 default) a single fit server is its own majority while the other
    // filter is still converging, so check the steady state.
    start({0, 3000});
    for (int i = 0; i < 12; ++i)
    {
        step();
    }
    const size_t count = sink.observations.size();
    for (int i = 0; i < 12; ++i)
    {
        step();
    }
    EXPECT_EQ(sink.observations.size(), count);
    EXPECT_FALSE(client.system().synchronised);
    EXPECT_EQ(sink.last_status(k_system), sync::reference_status::unsynchronised);
}

TEST_F(ntp_fixture, min_candidates_two_never_follows_a_lone_server)
{
    start({0, 3000}, true, 2);
    for (int i = 0; i < 24; ++i)
    {
        step();
    }
    EXPECT_TRUE(sink.observations.empty());
    EXPECT_FALSE(client.system().synchronised);
}

TEST_F(ntp_fixture, unsynchronised_server_is_not_a_candidate)
{
    start({37});
    // A server answering LI=3 / stratum 0 never produces samples (on-wire rejection).
    for (int i = 0; i < 4; ++i)
    {
        const size_t before = transport.sends.size();
        ASSERT_NE(client.service(), monotonic_time::max());
        ASSERT_GT(transport.sends.size(), before);
        response_spec spec;
        spec.leap = leap_indicator::unknown;
        spec.stratum = 0;
        spec.t2 = clock.to_realtime(clock.mono);
        spec.t3 = spec.t2;
        const auto resp = make_response(transport.sends.back().payload, spec);
        clock.advance(milliseconds{10});
        transport.deliver(server_address(0), resp);
        clock.advance(seconds{2});
    }
    EXPECT_TRUE(sink.observations.empty());
    EXPECT_FALSE(client.system().synchronised);
}

TEST_F(ntp_fixture, losing_a_server_keeps_the_rest_synchronised)
{
    start({36, 37, 38});
    for (int i = 0; i < 12; ++i)
    {
        step();
    }
    ASSERT_TRUE(client.system().synchronised);
    const size_t count = sink.observations.size();
    for (int i = 0; i < 12; ++i)
    {
        step(milliseconds{20}, {false, true, false});
    }
    EXPECT_EQ(client.association(1).reach(), 0U);
    EXPECT_FALSE(client.filter(1).output().valid);
    EXPECT_EQ(sink.last_status(2), sync::reference_status::unreachable);
    EXPECT_TRUE(client.system().synchronised);
    EXPECT_GT(sink.observations.size(), count);
}

TEST_F(ntp_fixture, configuration_bounds)
{
    std::vector<server_config> five(5);
    for (size_t i = 0; i < five.size(); ++i)
    {
        five[i].address = server_address(static_cast<uint8_t>(i));
    }
    EXPECT_EQ(client.configure(five), errc::no_resources);
    std::vector<server_config> bad(1);
    bad[0].address = server_address(0);
    bad[0].min_poll = 2;
    EXPECT_EQ(client.configure(bad), errc::invalid_argument);
    EXPECT_EQ(client.configure(std::span<const server_config>{}), errc::ok);
    EXPECT_EQ(client.attach(transport), errc::invalid_state); // nothing to poll
    EXPECT_EQ(client.service(), monotonic_time::max());
    EXPECT_TRUE(transport.sends.empty());
    ASSERT_EQ(client.configure(std::span<const server_config>{five.data(), 4}), errc::ok);
    ASSERT_EQ(client.attach(transport), errc::ok);
    EXPECT_EQ(client.configure(five), errc::invalid_state);
}

TEST_F(ntp_fixture, detach_reports_inactive_and_resets)
{
    start({36, 37, 38});
    for (int i = 0; i < 12; ++i)
    {
        step();
    }
    ASSERT_TRUE(client.system().synchronised);
    client.detach();
    EXPECT_EQ(sink.last_status(k_system), sync::reference_status::inactive);
    EXPECT_FALSE(client.system().synchronised);
    EXPECT_FALSE(client.filter(0).output().valid);
}

} // namespace
} // namespace chronos::ntp
