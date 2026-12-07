// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Chronos-to-Chronos scenarios on a virtual-time network: master/slave election, E2E and P2P
// delay, one-way asymmetry, rate error, hardware-domain timestamps, announce timeout and
// re-election.

#include "ptp_test_support.hpp"

#include <gtest/gtest.h>

#include <cstdlib>

namespace chronos::ptp
{
namespace
{

using test::network;

constexpr int64_t k_s = 1'000'000'000;
constexpr int64_t k_rt = 1'700'000'000LL * k_s;

port_config master_cfg(uint8_t id, uint8_t priority1 = 100)
{
    port_config c;
    c.identity = clock_identity{{id, id, id, 0xFF, 0xFE, id, id, id}};
    c.slave_only = false;
    c.priority1 = priority1;
    c.quality = clock_quality_fields{6, 0x21, 0x4E5D};
    c.log_announce_interval = 0;
    c.log_sync_interval = -2;
    c.log_min_delay_req_interval = -2;
    c.log_min_pdelay_req_interval = -2;
    return c;
}

port_config slave_cfg(uint8_t id)
{
    port_config c;
    c.identity = clock_identity{{id, id, id, 0xFF, 0xFE, id, id, id}};
    c.slave_only = true;
    c.log_announce_interval = 0;
    c.log_sync_interval = -2;
    c.log_min_delay_req_interval = -2;
    c.log_min_pdelay_req_interval = -2;
    c.reference = 7;
    return c;
}

void make_synchronised(network::node& n)
{
    n.clock.q.state = sync_state::synchronised;
    n.clock.q.tai_offset_valid = true;
    n.clock.q.tai_offset_s = 37;
    n.clock.q.leap = leap_indicator::none;
}

// Reference error of an observation made by @p s about master @p m (true UTC of m at the
// slave's local instant).
int64_t reference_error(const network& net, const network::node& m, const network::node& s,
                        const sync::time_observation& o)
{
    // Invert the slave's local timeline to true time (rate is applied per microsecond).
    int64_t t = o.local.time_since_epoch().count() - s.offset;
    t -= (t / 1000) * s.rate_ppb / 1'000'000;
    while (net.local_of(s, t) < o.local.time_since_epoch().count())
    {
        ++t;
    }
    while (net.local_of(s, t) > o.local.time_since_epoch().count())
    {
        --t;
    }
    const int64_t master_utc = net.local_of(m, t) + m.clock.realtime_offset;
    return o.reference.time_since_epoch().count() - master_utc;
}

TEST(ptp_network, e2e_two_step_slave_tracks_master_with_honest_uncertainty)
{
    network net;
    auto& m = net.add(master_cfg(0x10), 5 * k_s, k_rt);
    auto& s = net.add(slave_cfg(0x20), 123'456'789, k_rt + 999 * k_s);
    make_synchronised(m);
    s.ts_uncertainty = 50;
    m.ts_uncertainty = 50;
    net.start_all();
    EXPECT_EQ(m.port->state(), port_state::listening);
    EXPECT_EQ(s.port->state(), port_state::listening);

    net.run_until(10 * k_s);
    EXPECT_EQ(m.port->state(), port_state::master) << "announce timeout -> MASTER";
    EXPECT_EQ(s.port->state(), port_state::slave);
    ASSERT_TRUE(s.port->parent().has_value());
    EXPECT_EQ(s.port->parent().value(), m.port->identity());
    ASSERT_GT(s.sink.observations.size(), 10U);

    for (const auto& o : s.sink.observations)
    {
        EXPECT_EQ(o.source, 7);
        EXPECT_EQ(o.kind, sync::reference_kind::ptp);
        EXPECT_EQ(o.trust, trust_level::unauthenticated);
        EXPECT_TRUE(o.tai_offset_valid);
        EXPECT_EQ(o.tai_offset_s, 37);
        EXPECT_EQ(o.leap, leap_indicator::none);
        EXPECT_EQ(o.stratum, 1);
        EXPECT_EQ(o.root_error, nanoseconds{100}); // clockAccuracy 0x21
        EXPECT_NEAR(static_cast<double>(o.delay.count()), 10'000.0, 1.0);
        const int64_t err = reference_error(net, m, s, o);
        EXPECT_LE(std::llabs(err), 2) << err;
        EXPECT_LE(std::llabs(err), o.uncertainty.count());
        // rx 50 + delay unc (>= 50) + asymmetry bound = mean delay
        EXPECT_GE(o.uncertainty.count(), 50 + 50 + 10'000);
    }
    EXPECT_EQ(s.port->statistics().missing_timestamp, 0U);
    EXPECT_EQ(s.port->statistics().malformed, 0U);
    EXPECT_GT(m.port->statistics().tx[static_cast<size_t>(message_type::follow_up)], 10U);
    EXPECT_GT(m.port->statistics().tx[static_cast<size_t>(message_type::delay_resp)], 5U);
    // Status: inactive while initialising, unreachable while listening, reachable once a
    // master is selected.
    ASSERT_EQ(s.sink.statuses.size(), 3U);
    EXPECT_EQ(s.sink.statuses[0], sync::reference_status::inactive);
    EXPECT_EQ(s.sink.statuses[1], sync::reference_status::unreachable);
    EXPECT_EQ(s.sink.statuses[2], sync::reference_status::reachable);
}

TEST(ptp_network, path_asymmetry_stays_within_reported_uncertainty)
{
    network net;
    net.delay_ns = 5'000;
    net.asym_ns = 3'000; // master->slave 8 us, slave->master 5 us
    auto& m = net.add(master_cfg(0x10), 0, k_rt);
    auto& s = net.add(slave_cfg(0x20), 77, k_rt);
    make_synchronised(m);
    net.start_all();
    net.run_until(8 * k_s);
    ASSERT_FALSE(s.sink.observations.empty());
    for (const auto& o : s.sink.observations)
    {
        const int64_t err = reference_error(net, m, s, o);
        EXPECT_NEAR(static_cast<double>(err), -1'500.0, 2.0); // half the asymmetry
        EXPECT_LE(std::llabs(err), o.uncertainty.count());
    }
}

TEST(ptp_network, rate_error_and_synchronous_completions)
{
    network net;
    net.synchronous_completion = true; // tx completion re-enters the port inside send()
    auto& m = net.add(master_cfg(0x10), 0, k_rt);
    auto& s = net.add(slave_cfg(0x20), 0, k_rt);
    s.rate_ppb = 40'000; // slave oscillator 40 ppm fast
    make_synchronised(m);
    net.start_all();
    net.run_until(8 * k_s);
    ASSERT_FALSE(s.sink.observations.empty());
    for (const auto& o : s.sink.observations)
    {
        EXPECT_LE(std::llabs(reference_error(net, m, s, o)), o.uncertainty.count());
    }
    EXPECT_EQ(s.port->state(), port_state::slave);
}

TEST(ptp_network, p2p_delay_mechanism)
{
    network net;
    net.delay_ns = 2'500;
    auto mc = master_cfg(0x10);
    auto sc = slave_cfg(0x20);
    mc.delay = delay_mechanism::p2p;
    sc.delay = delay_mechanism::p2p;
    auto& m = net.add(mc, 3 * k_s, k_rt);
    auto& s = net.add(sc, 11, k_rt - 5 * k_s);
    make_synchronised(m);
    net.start_all();
    net.run_until(8 * k_s);
    EXPECT_EQ(s.port->state(), port_state::slave);
    ASSERT_TRUE(s.port->current_path_delay().has_value());
    EXPECT_EQ(s.port->current_path_delay().value().mean, nanoseconds{2'500});
    ASSERT_TRUE(m.port->current_path_delay().has_value()) << "both ends measure the link";
    ASSERT_FALSE(s.sink.observations.empty());
    for (const auto& o : s.sink.observations)
    {
        EXPECT_LE(std::llabs(reference_error(net, m, s, o)), 1);
    }
    EXPECT_EQ(s.port->statistics().tx[static_cast<size_t>(message_type::delay_req)], 0U);
    EXPECT_GT(s.port->statistics().tx[static_cast<size_t>(message_type::pdelay_req)], 5U);
    EXPECT_GT(s.port->statistics().tx[static_cast<size_t>(message_type::pdelay_resp)], 5U);
}

TEST(ptp_network, hardware_timestamps_through_correlator)
{
    network net;
    auto& m = net.add(master_cfg(0x10), 0, k_rt);
    // The slave's correlator maps hw = local + 42 s back to local with 7 ns uncertainty.
    linear_correlator::config cc;
    cc.hw_clock = 0;
    cc.rate_tolerance_ppb = 0;
    cc.sample_uncertainty = nanoseconds{7};
    cc.max_extrapolation = nanoseconds{1000 * k_s};
    linear_correlator corr(cc);
    ASSERT_EQ(corr.add_sample({nanoseconds{42 * k_s}, monotonic_time{nanoseconds{0}}, monotonic_time{nanoseconds{0}}}),
              errc::ok);
    ASSERT_EQ(corr.add_sample({nanoseconds{142 * k_s}, monotonic_time{nanoseconds{100 * k_s}},
                               monotonic_time{nanoseconds{100 * k_s}}}),
              errc::ok);
    auto sc = slave_cfg(0x20);
    sc.correlator = &corr;
    auto& s = net.add(sc, 0, k_rt);
    s.hardware = true;
    s.hw_offset = 42 * k_s;
    s.ts_uncertainty = 8;
    make_synchronised(m);
    net.start_all();
    net.run_until(6 * k_s);
    ASSERT_FALSE(s.sink.observations.empty());
    for (const auto& o : s.sink.observations)
    {
        EXPECT_LE(std::llabs(reference_error(net, m, s, o)), 1);
        EXPECT_GE(o.uncertainty.count(), 7 + 8);
    }
}

TEST(ptp_network, hardware_timestamps_without_correlator_are_not_used)
{
    network net;
    auto& m = net.add(master_cfg(0x10), 0, k_rt);
    auto& s = net.add(slave_cfg(0x20), 0, k_rt);
    s.hardware = true;
    make_synchronised(m);
    net.start_all();
    net.run_until(6 * k_s);
    EXPECT_TRUE(s.sink.observations.empty());
    EXPECT_GT(s.port->statistics().missing_timestamp, 0U);
    EXPECT_EQ(s.port->state(), port_state::uncalibrated);
}

bool is_master(port_state s)
{
    // An ordinary clock that timed out to MASTER and was never contradicted stays there; it
    // transmits exactly as GRAND_MASTER does.
    return s == port_state::master || s == port_state::grand_master;
}

TEST(ptp_network, bmca_elects_better_clock_and_other_slaves)
{
    network net;
    auto ca = master_cfg(0x10, 120);
    auto cb = master_cfg(0x30, 100); // better priority1
    ca.quality.clock_class = 248;     // class > 127 may become a slave
    cb.quality.clock_class = 248;
    auto& a = net.add(ca, 0, k_rt);
    auto& b = net.add(cb, 0, k_rt);
    make_synchronised(a);
    make_synchronised(b);
    net.start_all();
    net.run_until(12 * k_s);
    EXPECT_TRUE(is_master(b.port->state()));
    EXPECT_EQ(a.port->state(), port_state::slave);
    ASSERT_TRUE(a.port->parent().has_value());
    EXPECT_EQ(a.port->parent().value(), b.port->identity());
    EXPECT_FALSE(a.sink.observations.empty());
}

TEST(ptp_network, class_below_128_clocks_go_passive_not_slave)
{
    network net;
    auto& a = net.add(master_cfg(0x10, 120), 0, k_rt); // both class 6 (linuxptp M1/P1)
    auto& b = net.add(master_cfg(0x30, 100), 0, k_rt);
    net.start_all();
    net.run_until(12 * k_s);
    EXPECT_TRUE(is_master(b.port->state()));
    EXPECT_EQ(a.port->state(), port_state::passive);
    EXPECT_TRUE(a.sink.observations.empty());
}

TEST(ptp_network, announce_timeout_then_reelection_of_backup_master)
{
    network net;
    auto& primary = net.add(master_cfg(0x10, 50), 0, k_rt);
    auto& backup = net.add(master_cfg(0x30, 60), 0, k_rt);
    auto& s = net.add(slave_cfg(0x20), 0, k_rt);
    make_synchronised(primary);
    make_synchronised(backup);
    net.start_all();
    net.run_until(10 * k_s);
    ASSERT_EQ(s.port->state(), port_state::slave);
    ASSERT_EQ(s.port->parent().value(), primary.port->identity());
    EXPECT_EQ(backup.port->state(), port_state::passive); // class 6: P1

    primary.connected = false; // primary disappears
    const size_t before = s.sink.observations.size();
    const uint32_t timeouts = s.port->statistics().announce_timeouts;
    net.run_until(10 * k_s + 3 * k_s + k_s / 2);
    EXPECT_GT(s.port->statistics().announce_timeouts, timeouts);
    // The backup times out too, becomes master and must requalify at the slave.
    net.run_until(25 * k_s);
    EXPECT_TRUE(is_master(backup.port->state()));
    EXPECT_EQ(s.port->state(), port_state::slave);
    ASSERT_TRUE(s.port->parent().has_value());
    EXPECT_EQ(s.port->parent().value(), backup.port->identity());
    EXPECT_GT(s.sink.observations.size(), before);
    for (size_t i = before; i < s.sink.observations.size(); ++i)
    {
        EXPECT_LE(std::llabs(reference_error(net, backup, s, s.sink.observations[i])), 2);
    }
    // Status history went reachable -> unreachable -> reachable.
    bool saw_unreachable_after_reachable = false;
    bool reachable_seen = false;
    for (const auto st : s.sink.statuses)
    {
        if (st == sync::reference_status::reachable)
        {
            reachable_seen = true;
        }
        if (reachable_seen && st == sync::reference_status::unreachable)
        {
            saw_unreachable_after_reachable = true;
        }
    }
    EXPECT_TRUE(saw_unreachable_after_reachable);
    EXPECT_EQ(s.sink.statuses.back(), sync::reference_status::reachable);
}

TEST(ptp_network, unsynchronised_master_yields_untrusted_fallback_offset)
{
    network net;
    auto& m = net.add(master_cfg(0x10), 0, k_rt); // quality: tai offset unknown, unsynchronised
    auto& s = net.add(slave_cfg(0x20), 0, k_rt);
    net.start_all();
    net.run_until(6 * k_s);
    ASSERT_FALSE(s.sink.observations.empty());
    const auto& o = s.sink.observations.back();
    EXPECT_EQ(o.trust, trust_level::untrusted);
    EXPECT_FALSE(o.tai_offset_valid);
    EXPECT_EQ(o.stratum, 15);
    EXPECT_EQ(o.leap, leap_indicator::unknown);
    // Master announced the same fallback offset (37 s) it applied, so UTC is still consistent.
    EXPECT_LE(std::llabs(reference_error(net, m, s, o)), 2);
}

} // namespace
} // namespace chronos::ptp
