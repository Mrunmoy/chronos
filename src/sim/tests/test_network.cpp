// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/network.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

struct arrival
{
    true_time at;
    true_time sent;
    uint32_t seq;
};

struct recorder final : datagram_receiver
{
    explicit recorder(engine& e)
        : eng(e)
    {
    }
    void deliver(const datagram& p) override
    {
        uint32_t seq = 0;
        for (std::size_t i = 0; i < 4 && i < p.payload.size(); ++i)
        {
            seq |= static_cast<uint32_t>(p.payload[i]) << (8U * i);
        }
        got.push_back({eng.now(), p.sent, seq});
    }
    engine& eng;
    std::vector<arrival> got;
};

struct two_nodes
{
    explicit two_nodes(uint64_t seed = 99)
        : net(eng, seed)
        , a(net.add_node("a"))
        , b(net.add_node("b"))
        , rx_a(eng)
        , rx_b(eng)
    {
        EXPECT_EQ(net.bind(ep_a, a, rx_a), errc::ok);
        EXPECT_EQ(net.bind(ep_b, b, rx_b), errc::ok);
    }

    void send_ab(uint32_t seq, std::size_t size = 32)
    {
        std::vector<uint8_t> p(size, 0);
        for (std::size_t i = 0; i < 4; ++i)
        {
            p[i] = static_cast<uint8_t>(seq >> (8U * i));
        }
        net.transmit(a, ep_a, ep_b, p);
    }

    /// Send @p n packets a->b, one every @p spacing, then drain.
    void stream(uint32_t n, nanoseconds spacing)
    {
        for (uint32_t i = 0; i < n; ++i)
        {
            send_ab(i);
            eng.run_for(spacing);
        }
        eng.run_all(10'000'000);
    }

    static double mean_delay_us(const link_stats& s)
    {
        return static_cast<double>(s.delay_sum_ns) / static_cast<double>(s.delivered) / 1000.0;
    }

    engine eng;
    network net;
    node_id a;
    node_id b;
    sync::endpoint ep_a = sync::endpoint::ipv4(10, 0, 0, 1, 319);
    sync::endpoint ep_b = sync::endpoint::ipv4(10, 0, 0, 2, 319);
    recorder rx_a;
    recorder rx_b;
};

TEST(network, fixed_delay_without_impairments)
{
    two_nodes n;
    link_config c;
    c.delay = 250us;
    n.net.connect_symmetric(n.a, n.b, c);
    n.stream(100, 1ms);
    ASSERT_EQ(n.rx_b.got.size(), 100U);
    for (const auto& r : n.rx_b.got)
    {
        ASSERT_EQ(r.at - r.sent, 250us);
    }
    const link_stats& s = n.net.stats(n.a, n.b);
    EXPECT_EQ(s.offered, 100U);
    EXPECT_EQ(s.delivered, 100U);
}

TEST(network, asymmetry_splits_round_trip)
{
    two_nodes n;
    link_config c;
    c.delay = 1ms;
    n.net.connect_symmetric(n.a, n.b, c, 41us);
    EXPECT_EQ(n.net.link(n.a, n.b).delay, 1ms + 20500ns);
    EXPECT_EQ(n.net.link(n.b, n.a).delay, 1ms - 20500ns);
    EXPECT_EQ(n.net.link(n.a, n.b).delay - n.net.link(n.b, n.a).delay, 41us);
}

TEST(network, loss_rate_within_tolerance)
{
    two_nodes n;
    link_config c;
    c.loss = 0.1;
    n.net.connect_symmetric(n.a, n.b, c);
    n.stream(100'000, 10us);
    const link_stats& s = n.net.stats(n.a, n.b);
    const double rate = static_cast<double>(s.lost) / static_cast<double>(s.offered);
    // Binomial sd = sqrt(0.09 / 1e5) ~ 0.00095; allow 5 sd.
    EXPECT_NEAR(rate, 0.1, 0.005);
    EXPECT_EQ(s.delivered + s.lost, s.offered);
    EXPECT_EQ(n.rx_b.got.size(), s.delivered);
}

TEST(network, uniform_jitter_statistics)
{
    two_nodes n;
    link_config c;
    c.delay = 100us;
    c.jitter = jitter_kind::uniform;
    c.jitter_param = 100us;
    n.net.connect_symmetric(n.a, n.b, c);
    n.stream(50'000, 10us);
    const link_stats& s = n.net.stats(n.a, n.b);
    EXPECT_GE(s.delay_min_ns, 100'000);
    EXPECT_LE(s.delay_max_ns, 200'000);
    // Mean of U[0,100us] is 50 us, sd 28.9 us; standard error 0.13 us.
    EXPECT_NEAR(two_nodes::mean_delay_us(s), 150.0, 0.7);
}

TEST(network, normal_and_exponential_jitter_means)
{
    {
        two_nodes n;
        link_config c;
        c.delay = 0ns;
        c.jitter = jitter_kind::normal;
        c.jitter_param = 10us;
        n.net.connect_symmetric(n.a, n.b, c);
        n.stream(50'000, 10us);
        // Half-normal mean = sd * sqrt(2/pi) = 7.979 us; standard error ~0.027 us.
        EXPECT_NEAR(two_nodes::mean_delay_us(n.net.stats(n.a, n.b)),
                    10.0 * std::sqrt(2.0 / std::numbers::pi), 0.15);
    }
    {
        two_nodes n;
        link_config c;
        c.delay = 0ns;
        c.jitter = jitter_kind::exponential;
        c.jitter_param = 20us;
        n.net.connect_symmetric(n.a, n.b, c);
        n.stream(50'000, 10us);
        // Exponential mean 20 us; standard error 0.09 us.
        EXPECT_NEAR(two_nodes::mean_delay_us(n.net.stats(n.a, n.b)), 20.0, 0.5);
    }
}

TEST(network, duplication_rate_within_tolerance)
{
    two_nodes n;
    link_config c;
    c.duplicate = 0.05;
    n.net.connect_symmetric(n.a, n.b, c);
    n.stream(100'000, 10us);
    const link_stats& s = n.net.stats(n.a, n.b);
    EXPECT_NEAR(static_cast<double>(s.duplicated) / 100'000.0, 0.05, 0.004);
    EXPECT_EQ(n.rx_b.got.size(), 100'000U + s.duplicated);
}

TEST(network, reordering_produces_out_of_order_arrivals)
{
    two_nodes n;
    link_config c;
    c.delay = 100us;
    c.reorder = 0.2;
    c.reorder_delay = 35us;
    n.net.connect_symmetric(n.a, n.b, c);
    n.stream(20'000, 10us);
    const link_stats& s = n.net.stats(n.a, n.b);
    EXPECT_NEAR(static_cast<double>(s.reordered) / 20'000.0, 0.2, 0.015);
    uint32_t inversions = 0;
    for (std::size_t i = 1; i < n.rx_b.got.size(); ++i)
    {
        if (n.rx_b.got[i].seq < n.rx_b.got[i - 1].seq)
        {
            ++inversions;
        }
    }
    EXPECT_GT(inversions, 1000U);
}

TEST(network, partition_drops_and_heal_restores)
{
    two_nodes n;
    n.net.connect_symmetric(n.a, n.b, {});
    n.net.set_partition({n.a}, {n.b}, true);
    n.stream(10, 1ms);
    EXPECT_TRUE(n.rx_b.got.empty());
    EXPECT_EQ(n.net.stats(n.a, n.b).dropped_down, 10U);
    n.net.set_partition({n.a}, {n.b}, false);
    n.stream(10, 1ms);
    EXPECT_EQ(n.rx_b.got.size(), 10U);
}

TEST(network, in_flight_packet_survives_link_down)
{
    two_nodes n;
    link_config c;
    c.delay = 1ms;
    n.net.connect_symmetric(n.a, n.b, c);
    n.send_ab(1);
    n.eng.run_for(500us);
    n.net.set_connection_up(n.a, n.b, false);
    n.eng.run_all(100);
    EXPECT_EQ(n.rx_b.got.size(), 1U);
}

TEST(network, bandwidth_serialises_back_to_back_packets)
{
    two_nodes n;
    link_config c;
    c.delay = 10us;
    c.bandwidth_bps = 1'000'000;
    n.net.connect_symmetric(n.a, n.b, c);
    for (uint32_t i = 0; i < 5; ++i)
    {
        n.send_ab(i, 125); // 1000 bits = 1 ms on the wire
    }
    n.eng.run_all(100);
    ASSERT_EQ(n.rx_b.got.size(), 5U);
    for (uint32_t i = 0; i < 5; ++i)
    {
        EXPECT_EQ(n.rx_b.got[i].at, true_time{nanoseconds{(i + 1) * 1'000'000 + 10'000}});
    }
}

TEST(network, unbound_destination_is_undeliverable)
{
    two_nodes n;
    link_config c;
    c.delay = 1ms;
    n.net.connect_symmetric(n.a, n.b, c);
    n.send_ab(1);
    n.net.unbind(n.ep_b);
    n.eng.run_all(100);
    EXPECT_TRUE(n.rx_b.got.empty());
    EXPECT_EQ(n.net.stats(n.a, n.b).undeliverable, 1U);
    EXPECT_EQ(n.net.bind(n.ep_a, n.b, n.rx_b), errc::busy);
}

TEST(network, loopback_delivers_immediately)
{
    two_nodes n;
    const auto ep = sync::endpoint::ipv4(10, 0, 0, 1, 1);
    recorder local{n.eng};
    ASSERT_EQ(n.net.bind(ep, n.a, local), errc::ok);
    const std::array<uint8_t, 4> p{7, 0, 0, 0};
    n.eng.run_for(5us);
    n.net.transmit(n.a, n.ep_a, ep, p);
    n.eng.run_all(10);
    ASSERT_EQ(local.got.size(), 1U);
    EXPECT_EQ(local.got[0].at, true_time{5us});
}

std::vector<int64_t> arrival_times(uint64_t seed, bool cross_traffic)
{
    engine eng;
    network net{eng, seed};
    const node_id a = net.add_node("a");
    const node_id b = net.add_node("b");
    const node_id c = net.add_node("c");
    recorder rb{eng};
    recorder rc{eng};
    const auto ea = sync::endpoint::ipv4(1, 1, 1, 1, 1);
    const auto eb = sync::endpoint::ipv4(2, 2, 2, 2, 2);
    const auto ec = sync::endpoint::ipv4(3, 3, 3, 3, 3);
    EXPECT_EQ(net.bind(eb, b, rb), errc::ok);
    EXPECT_EQ(net.bind(ec, c, rc), errc::ok);
    link_config cfg;
    cfg.jitter = jitter_kind::exponential;
    cfg.jitter_param = 30us;
    cfg.loss = 0.05;
    net.connect_symmetric(a, b, cfg);
    net.connect_symmetric(a, c, cfg);
    const std::array<uint8_t, 8> p{};
    for (int i = 0; i < 2000; ++i)
    {
        net.transmit(a, ea, eb, p);
        if (cross_traffic)
        {
            net.transmit(a, ea, ec, p);
        }
        eng.run_for(20us);
    }
    eng.run_all(1'000'000);
    std::vector<int64_t> out;
    for (const auto& r : rb.got)
    {
        out.push_back(r.at.time_since_epoch().count());
    }
    return out;
}

TEST(network, impairments_are_reproducible_and_per_link)
{
    const auto first = arrival_times(7, false);
    EXPECT_EQ(first, arrival_times(7, false));
    EXPECT_EQ(first, arrival_times(7, true)); // other links' traffic does not perturb a->b
    EXPECT_NE(first, arrival_times(8, false));
}

} // namespace
} // namespace chronos::sim
