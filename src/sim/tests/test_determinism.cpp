// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/scenario.hpp"
#include "exchange.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

/// Every impairment and model feature at once: three drifting nodes (temperature, aging +
/// random walk, frequency step, coarse 24-bit counter), a jittery lossy duplicating reordering
/// asymmetric network, a clockevent re-armed from its own handler, a reference outage and a
/// faulty secondary server. Returns the CSV trace.
std::string run_golden(uint64_t seed)
{
    scenario s{"golden", seed};
    trace_recorder& tr = s.trace();

    node_config a;
    a.name = "tcxo";
    a.oscillator.nominal_hz = 19'200'000;
    a.oscillator.offset_ppm = 1.5;
    a.oscillator.temp_linear_ppm_per_c = 0.02;
    a.oscillator.temperature = {
        {true_time{0s}, 20.0}, {true_time{60s}, 35.0}, {true_time{120s}, 15.0}};
    a.counter.width_bits = 32;
    a.counter.read_jitter = 40ns;

    node_config b;
    b.name = "xtal";
    b.oscillator.nominal_hz = 32'768;
    b.oscillator.offset_ppm = -18.0;
    b.oscillator.aging_ppm_per_day = 3.0;
    b.oscillator.temp_quadratic_ppm_per_c2 = -0.034;
    b.oscillator.temperature = {{true_time{0s}, 5.0}, {true_time{120s}, 45.0}};
    b.oscillator.random_walk_ppm_per_sqrt_s = 0.05;
    b.oscillator.segment = 100ms;
    b.counter.width_bits = 24;
    b.with_clockevent = true;
    b.clockevent.irq_latency = 5us;
    b.clockevent.irq_jitter = 3us;
    b.clockevent.miss_probability = 0.1;

    node_config c;
    c.name = "fast";
    c.oscillator.nominal_hz = 1'000'000'000;
    c.oscillator.offset_ppm = 75.0;
    c.oscillator.random_walk_ppm_per_sqrt_s = 0.002;
    c.counter.width_bits = 64;
    c.counter.quantum_ticks = 4;

    sim_node& na = s.add_node(a);
    sim_node& nb = s.add_node(b);
    sim_node& nc = s.add_node(c);
    reference_node& bad = s.add_reference_node("bad", {});
    bad.clock().schedule_step(true_time{70s}, -3ms);
    bad.clock().schedule_rate_error(true_time{80s}, 20'000);

    link_config l;
    l.delay = 300us;
    l.jitter = jitter_kind::normal;
    l.jitter_param = 40us;
    l.loss = 0.05;
    l.duplicate = 0.02;
    l.reorder = 0.05;
    l.reorder_delay = 120us;
    l.bandwidth_bps = 10'000'000;
    tr.set_parameter("link.delay_ns", l.delay.count());
    tr.set_parameter("link.jitter", std::string{"normal"});
    tr.set_parameter("link.jitter_ns", l.jitter_param.count());
    tr.set_parameter("link.loss", l.loss);
    tr.set_parameter("link.duplicate", l.duplicate);
    tr.set_parameter("link.reorder", l.reorder);
    tr.set_parameter("link.reorder_delay_ns", l.reorder_delay.count());
    tr.set_parameter("link.bandwidth_bps", l.bandwidth_bps);
    tr.set_parameter("link.asymmetry_ns", int64_t{25'000});
    for (sim_node* n : {&na, &nb, &nc})
    {
        s.net().connect_symmetric(n->id(), s.reference().id(), l, 25us);
        s.net().connect_symmetric(n->id(), bad.id(), l);
    }

    const auto server_ep = sync::endpoint::ipv4(10, 0, 0, 1, 123);
    const auto bad_ep = sync::endpoint::ipv4(10, 0, 0, 2, 123);
    sim_transport_config sc;
    sc.local = server_ep;
    sc.hardware_clock = &s.reference().clock();
    sim_transport& st = s.reference().add_transport(sc);
    sc.local = bad_ep;
    sc.hardware_clock = &bad.clock();
    sim_transport& bt = bad.add_transport(sc);
    test::echo_server server{st, s.reference().clock()};
    test::echo_server bad_server{bt, bad.clock()};

    tr.set_columns({"t_ns", "node", "kind", "a", "b", "c", "d"});
    std::vector<std::unique_ptr<test::poll_client>> clients;
    uint8_t index = 0;
    for (sim_node* n : {&na, &nb, &nc})
    {
        for (const auto& [ep, name] : {std::pair{server_ep, "ref"}, std::pair{bad_ep, "bad"}})
        {
            sim_transport_config cc;
            cc.local = sync::endpoint::ipv4(10, 0, 1, index++, 123);
            cc.hardware_clock = &n->free_clock();
            cc.hw_quantum = 8ns;
            sim_transport& ct = n->add_transport(cc);
            auto client = std::make_unique<test::poll_client>(s.eng(), ct, ep);
            const std::string node = n->name();
            const std::string kind = std::string{"x_"} + name;
            client->on_result = [&s, &tr, node, kind](const test::exchange_result& r)
            {
                tr.add_row({s.eng().now().time_since_epoch().count(), node, kind, r.sequence, r.t1,
                            r.t2, r.t4});
            };
            client->start(true_time{nanoseconds{index * 7'000'000}}, 250ms);
            clients.push_back(std::move(client));
        }
    }

    struct rearm final : clockevent::clockevent_handler
    {
        void on_clockevent(ticks now) noexcept override
        {
            tr->add_row({eng->now().time_since_epoch().count(), std::string{"xtal"},
                         std::string{"alarm"}, now.value, uint64_t{0}, int64_t{0}, int64_t{0}});
            (void)dev->program(ticks{(now.value + 3277U) & 0xFFFFFFU});
        }
        engine* eng{nullptr};
        trace_recorder* tr{nullptr};
        sim_clockevent* dev{nullptr};
    } alarm;
    alarm.eng = &s.eng();
    alarm.tr = &tr;
    alarm.dev = nb.clockevent();
    nb.clockevent()->set_handler(&alarm);
    (void)nb.clockevent()->program(ticks{3277});
    // A missed alarm is never re-armed by its handler; the watchdog restarts the chain.
    s.sample_every(true_time{0s}, 1s,
                   [&]
                   {
                       if (!nb.clockevent()->armed())
                       {
                           (void)nb.clockevent()->program(
                               ticks{(nb.counter().read() + 3277U) & 0xFFFFFFU});
                       }
                       for (sim_node* n : {&na, &nb, &nc})
                       {
                           tr.add_row({s.eng().now().time_since_epoch().count(), n->name(),
                                       std::string{"sample"}, n->counter().read(),
                                       n->osc().frequency_error_at(s.eng().now()),
                                       n->free_clock().monotonic_now().time_since_epoch().count(),
                                       static_cast<int64_t>(n->osc().segments_generated())});
                       }
                   });

    s.schedule_partition(true_time{40s}, true_time{45s}, {na.id(), nb.id(), nc.id()},
                         {s.reference().id()});
    s.run_until(true_time{120s});
    return tr.csv();
}

// Golden checksum of run_golden(k_seed). It changes only when simulation semantics change;
// update it deliberately (the failure message prints the new value) and say why in the commit.
constexpr uint64_t k_seed = 20261207;
constexpr uint64_t k_golden = 0x30183BBA23A3BA6FULL;

TEST(determinism, same_seed_gives_identical_trace)
{
    const std::string first = run_golden(k_seed);
    const std::string second = run_golden(k_seed);
    EXPECT_GT(first.size(), 10'000U);
    EXPECT_EQ(first, second);
}

TEST(determinism, different_seed_gives_different_trace)
{
    EXPECT_NE(run_golden(k_seed), run_golden(k_seed + 1));
}

TEST(determinism, golden_checksum)
{
    const std::string csv = run_golden(k_seed);
    const uint64_t sum = fnv1a64(csv);
    char hex[32];
    std::snprintf(hex, sizeof(hex), "0x%016llX", static_cast<unsigned long long>(sum));
    EXPECT_EQ(sum, k_golden) << "golden checksum is now " << hex;
}

} // namespace
} // namespace chronos::sim
