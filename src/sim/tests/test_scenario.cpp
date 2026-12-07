// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/scenario.hpp"
#include "exchange.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

const auto k_server_ep = sync::endpoint::ipv4(10, 0, 0, 1, 123);

sync::endpoint client_ep(uint8_t i)
{
    return sync::endpoint::ipv4(10, 0, 1, i, 123);
}

node_config drifting(const std::string& name, double ppm)
{
    node_config c;
    c.name = name;
    c.oscillator.nominal_hz = 100'000'000;
    c.oscillator.offset_ppm = ppm;
    c.counter.width_bits = 32;
    return c;
}

sim_transport_config hw_transport(sync::endpoint local, timestamp_clock& clock)
{
    sim_transport_config c;
    c.local = local;
    c.hardware_clock = &clock;
    c.hw_quantum = 8ns;
    return c;
}

TEST(scenario, nodes_drift_independently)
{
    scenario s{"drift", 11};
    sim_node& fast = s.add_node(drifting("fast", 40.0));
    sim_node& slow = s.add_node(drifting("slow", -25.0));
    node_config noisy = drifting("noisy", 0.0);
    noisy.oscillator.random_walk_ppm_per_sqrt_s = 0.01;
    sim_node& walk = s.add_node(noisy);
    s.run_for(std::chrono::hours{1});
    const double t_s = 3600.0;
    const auto error_s = [&](sim_node& n)
    {
        return static_cast<double>(
                   n.free_clock().monotonic_now().time_since_epoch().count() -
                   s.reference().clock().monotonic_now().time_since_epoch().count()) /
               1e9;
    };
    EXPECT_NEAR(error_s(fast), 40e-6 * t_s, 2e-8); // one 10 ns tick
    EXPECT_NEAR(error_s(slow), -25e-6 * t_s, 2e-8);
    EXPECT_NE(error_s(walk), 0.0);
    EXPECT_LT(std::fabs(error_s(walk)), 0.01 * 1e-6 * std::sqrt(t_s) * t_s * 3.0);
    EXPECT_EQ(s.net().node_name(fast.id()), "fast");
    EXPECT_EQ(s.node_count(), 3U);
}

TEST(scenario, trace_records_seed_and_parameters)
{
    scenario s{"params", 0xABCDEF};
    (void)s.add_node(drifting("n0", 12.5));
    s.trace().set_parameter("link.delay_ns", int64_t{100'000});
    s.trace().set_columns({"t_ns", "value"});
    s.trace().add_row({int64_t{0}, 1.25});
    s.trace().add_row({int64_t{1'000'000'000}, -0.1});
    const std::string csv = s.trace().csv();
    EXPECT_NE(csv.find("# chronos-sim trace v1\n# scenario=params\n# seed=11259375\n"),
              std::string::npos);
    EXPECT_NE(csv.find("# node.n0.offset_ppm=12.5\n"), std::string::npos);
    EXPECT_NE(csv.find("# node.n0.nominal_hz=100000000\n"), std::string::npos);
    EXPECT_NE(csv.find("# link.delay_ns=100000\n"), std::string::npos);
    EXPECT_NE(csv.find("t_ns,value\n0,1.25\n1000000000,-0.1\n"), std::string::npos);

    const std::string path = ::testing::TempDir() + "chronos_sim_trace_test.csv";
    ASSERT_EQ(s.trace().write(path), errc::ok);
    std::ifstream in(path, std::ios::binary);
    std::stringstream buf;
    buf << in.rdbuf();
    EXPECT_EQ(buf.str(), csv);
    std::remove(path.c_str());
}

TEST(scenario, reference_loss_and_recovery)
{
    scenario s{"outage", 3};
    sim_node& n = s.add_node(drifting("client", 10.0));
    link_config l;
    l.delay = 200us;
    s.net().connect_symmetric(n.id(), s.reference().id(), l);
    sim_transport& st =
        s.reference().add_transport(hw_transport(k_server_ep, s.reference().clock()));
    sim_transport& ct = n.add_transport(hw_transport(client_ep(1), n.free_clock()));
    test::echo_server server{st, s.reference().clock()};
    test::poll_client client{s.eng(), ct, k_server_ep};
    client.start(true_time{0s}, 100ms);

    // Network partition 10..20 s, then the server's interface goes down 30..40 s.
    s.schedule_partition(true_time{10s}, true_time{20s}, {n.id()}, {s.reference().id()});
    s.schedule_transport_state(true_time{30s}, st, sync::transport_state::unavailable);
    s.schedule_transport_state(true_time{40s}, st, sync::transport_state::available);
    s.run_until(true_time{50s} - 1ns);

    int during_partition = 0;
    int during_down = 0;
    int healthy = 0;
    for (const auto& r : client.results)
    {
        const int64_t sent_s = static_cast<int64_t>(r.sequence) / 10;
        if (sent_s >= 10 && sent_s < 20)
        {
            ++during_partition;
        }
        else if (sent_s >= 30 && sent_s < 40)
        {
            ++during_down;
        }
        else
        {
            ++healthy;
        }
    }
    EXPECT_EQ(during_partition, 0);
    EXPECT_EQ(during_down, 0);
    EXPECT_EQ(healthy, 300); // 0..10, 20..30, 40..50 s at 10 Hz
    EXPECT_EQ(client.sent, 500U);
}

TEST(scenario, faulty_server_step_is_visible_to_clients)
{
    scenario s{"faulty", 5};
    sim_node& n = s.add_node(drifting("client", 0.0));
    reference_node& bad = s.add_reference_node("bad", {});
    s.net().connect_symmetric(n.id(), bad.id(), {});
    sim_transport& st = bad.add_transport(hw_transport(k_server_ep, bad.clock()));
    sim_transport& ct = n.add_transport(hw_transport(client_ep(1), n.free_clock()));
    test::echo_server server{st, bad.clock()};
    test::poll_client client{s.eng(), ct, k_server_ep};
    client.start(true_time{0s}, 1s);
    bad.clock().schedule_step(true_time{5500ms}, 2s);
    s.run_until(true_time{10s});
    ASSERT_GE(client.results.size(), 9U);
    for (const auto& r : client.results)
    {
        const int64_t offset = r.t2 - (r.t1 + r.t4) / 2;
        if (r.sequence <= 5) // polls at whole seconds; the step is at 5.5 s
        {
            EXPECT_LT(std::llabs(offset), 1000) << r.sequence;
        }
        else
        {
            EXPECT_NEAR(static_cast<double>(offset), 2e9, 1000.0) << r.sequence;
        }
    }
}

TEST(scenario, leap_indicator_reaches_clients)
{
    reference_clock_config rc;
    rc.utc_at_start = realtime_time{std::chrono::seconds{1'483'228'770}}; // 23:59:30 UTC
    rc.tai_minus_utc_s = 36;
    scenario s{"leap", 9, rc};
    sim_node& n = s.add_node(drifting("client", 0.0));
    s.net().connect_symmetric(n.id(), s.reference().id(), {});
    sim_transport& st =
        s.reference().add_transport(hw_transport(k_server_ep, s.reference().clock()));
    sim_transport& ct = n.add_transport(hw_transport(client_ep(2), n.free_clock()));
    test::echo_server server{st, s.reference().clock()};
    test::poll_client client{s.eng(), ct, k_server_ep};
    client.start(true_time{0s}, 1s);
    s.reference().clock().schedule_leap(true_time{10s}, true_time{30s}, leap_indicator::insert);
    s.run_until(true_time{40s} - 1ns);
    ASSERT_EQ(client.results.size(), 40U);
    for (const auto& r : client.results)
    {
        const bool announced = r.sequence >= 10 && r.sequence < 30;
        EXPECT_EQ(r.leap,
                  static_cast<uint8_t>(announced ? leap_indicator::insert : leap_indicator::none))
            << r.sequence;
    }
    // After the leap the server's realtime is one second behind true-time-derived UTC.
    EXPECT_EQ(s.reference().clock().realtime_now(),
              rc.utc_at_start + s.eng().now().time_since_epoch() - 1s);
    EXPECT_EQ(s.reference().clock().quality().tai_offset_s, 37);
}

TEST(scenario, node_with_clockevent_fires_on_its_own_counter)
{
    scenario s{"alarm", 1};
    node_config c = drifting("timer", 500.0);
    c.with_clockevent = true;
    c.clockevent.irq_latency = 1us;
    sim_node& n = s.add_node(c);
    ASSERT_NE(n.clockevent(), nullptr);
    struct handler final : clockevent::clockevent_handler
    {
        void on_clockevent(ticks) noexcept override
        {
            ++fired;
        }
        int fired{0};
    } h;
    n.clockevent()->set_handler(&h);
    // 1e8 ticks at 100 MHz + 500 ppm arrive 499.75 us before one true second.
    ASSERT_EQ(n.clockevent()->program(ticks{100'000'000}), errc::ok);
    EXPECT_EQ(n.clockevent()->handler_time(), n.osc().time_at_ticks(100'000'000) + 1us);
    EXPECT_NEAR(static_cast<double>(n.clockevent()->handler_time().time_since_epoch().count()),
                1e9 / 1.0005 + 1000.0, 2.0);
    s.run_for(2s);
    EXPECT_EQ(h.fired, 1);
}

} // namespace
} // namespace chronos::sim
