// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Receive-path tests with hand-built packets: qualification, sequence handling, malformed,
// duplicate and reordered input, two-step matching, transport lifecycle.

#include "ptp_test_support.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace chronos::ptp
{
namespace
{

using test::fake_clock;
using test::manual_transport;
using test::recording_sink;

constexpr int64_t k_s = 1'000'000'000;

const clock_identity k_me{{0xAA, 0xAA, 0xAA, 0xFF, 0xFE, 0xAA, 0xAA, 0xAA}};
const port_identity k_master{clock_identity{{0x11, 0x11, 0x11, 0xFF, 0xFE, 0x11, 0x11, 0x11}}, 1};
const port_identity k_other{clock_identity{{0x22, 0x22, 0x22, 0xFF, 0xFE, 0x22, 0x22, 0x22}}, 1};

class port_fixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        cfg.identity = k_me;
        cfg.log_announce_interval = 0;
        cfg.log_min_delay_req_interval = 0;
        cfg.use_udp_ipv4_multicast();
        clock.mono = 100 * k_s;
    }

    void start()
    {
        port = std::make_unique<ordinary_clock>(cfg, tp, clock, sink);
        ASSERT_EQ(port->start(), errc::ok);
    }

    std::vector<uint8_t> bytes(const message& m)
    {
        std::vector<uint8_t> v(256);
        const auto n = encode(m, v);
        EXPECT_TRUE(n.has_value());
        v.resize(n.value_or(0));
        return v;
    }

    void rx(const message& m, int64_t rx_local = -1)
    {
        sync::transport_timestamp ts;
        ts.kind = sync::timestamp_kind::software;
        ts.value = nanoseconds{rx_local < 0 ? clock.mono : rx_local};
        const auto v = bytes(m);
        tp.observer->on_receive(sync::endpoint{}, v, ts);
    }

    message announce(const port_identity& from, uint16_t seq, uint8_t priority1 = 100)
    {
        message m;
        m.hdr.type = message_type::announce;
        m.hdr.source = from;
        m.hdr.sequence_id = seq;
        m.hdr.flags = flag::ptp_timescale | flag::utc_offset_valid | flag::time_traceable;
        m.hdr.log_message_interval = 0;
        m.announce.current_utc_offset = 37;
        m.announce.grandmaster_priority1 = priority1;
        m.announce.grandmaster_quality = clock_quality_fields{6, 0x22, 0x4000};
        m.announce.grandmaster_identity = from.clock;
        m.announce.steps_removed = 2;
        return m;
    }

    message sync_msg(uint16_t seq, bool two_step, int64_t origin_ns, int64_t corr_ns = 0)
    {
        message m;
        m.hdr.type = message_type::sync;
        m.hdr.source = k_master;
        m.hdr.sequence_id = seq;
        m.hdr.flags = two_step ? flag::two_step : 0;
        m.hdr.correction = time_interval::from_ns(nanoseconds{corr_ns});
        m.timestamp = ptp_timestamp::from_ns(nanoseconds{origin_ns}).value();
        return m;
    }

    message follow_up(uint16_t seq, int64_t origin_ns, int64_t corr_ns = 0)
    {
        message m;
        m.hdr.type = message_type::follow_up;
        m.hdr.source = k_master;
        m.hdr.sequence_id = seq;
        m.hdr.correction = time_interval::from_ns(nanoseconds{corr_ns});
        m.timestamp = ptp_timestamp::from_ns(nanoseconds{origin_ns}).value();
        return m;
    }

    message delay_resp(uint16_t seq, int64_t t4_ns, const port_identity& requester)
    {
        message m;
        m.hdr.type = message_type::delay_resp;
        m.hdr.source = k_master;
        m.hdr.sequence_id = seq;
        m.hdr.log_message_interval = 0;
        m.timestamp = ptp_timestamp::from_ns(nanoseconds{t4_ns}).value();
        m.port = requester;
        return m;
    }

    // Three announces one second apart: first creates the record, next two qualify it.
    void become_slave()
    {
        for (uint16_t i = 0; i < 3; ++i)
        {
            rx(announce(k_master, i));
            clock.mono += k_s;
        }
        ASSERT_EQ(port->state(), port_state::uncalibrated);
    }

    // Complete a Delay_Req/Delay_Resp exchange so a path delay exists. Master time is local
    // time + k_offset; one-way delay 1000 ns.
    static constexpr int64_t k_offset = 1'800'000'000LL * k_s;
    void complete_delay_exchange(uint16_t sync_seq)
    {
        const size_t sent_before = tp.log.size();
        const int64_t t2 = clock.mono;
        rx(sync_msg(sync_seq, false, t2 + k_offset - 1000), t2);
        ASSERT_GT(tp.log.size(), sent_before);
        const auto& req = tp.log.back();
        message m;
        ASSERT_EQ(decode(req.bytes, m), errc::ok);
        ASSERT_EQ(m.hdr.type, message_type::delay_req);
        const int64_t t3 = t2 + 500;
        sync::transport_timestamp tx;
        tx.kind = sync::timestamp_kind::software;
        tx.value = nanoseconds{t3};
        tp.observer->on_tx_complete(req.token, errc::ok, tx);
        rx(delay_resp(m.hdr.sequence_id, t3 + k_offset + 1000, port->identity()));
    }

    port_config cfg;
    fake_clock clock;
    manual_transport tp;
    recording_sink sink;
    std::unique_ptr<ordinary_clock> port;
};

TEST_F(port_fixture, rejects_bad_configuration_and_double_start)
{
    cfg.log_sync_interval = 23;
    port = std::make_unique<ordinary_clock>(cfg, tp, clock, sink);
    EXPECT_EQ(port->start(), errc::invalid_argument);
    cfg.log_sync_interval = 0;
    cfg.port_number = 0;
    port = std::make_unique<ordinary_clock>(cfg, tp, clock, sink);
    EXPECT_EQ(port->start(), errc::invalid_argument);
    cfg.port_number = 1;
    start();
    EXPECT_EQ(port->start(), errc::invalid_state);
    ordinary_clock second(cfg, tp, clock, sink);
    EXPECT_EQ(second.start(), errc::busy);
}

TEST_F(port_fixture, qualification_needs_two_current_announces_after_the_first)
{
    start();
    rx(announce(k_master, 0));
    clock.mono += k_s;
    rx(announce(k_master, 1));
    EXPECT_EQ(port->state(), port_state::listening);
    clock.mono += k_s;
    rx(announce(k_master, 2));
    EXPECT_EQ(port->state(), port_state::uncalibrated);
    EXPECT_EQ(port->parent().value(), k_master);
}

TEST_F(port_fixture, stale_announces_do_not_qualify)
{
    start();
    rx(announce(k_master, 0));
    clock.mono += k_s;
    rx(announce(k_master, 1));
    clock.mono += 5 * k_s; // > 4 announce intervals: previous one expired
    rx(announce(k_master, 2));
    EXPECT_EQ(port->state(), port_state::listening);
    clock.mono += k_s;
    rx(announce(k_master, 3));
    EXPECT_EQ(port->state(), port_state::uncalibrated);
}

TEST_F(port_fixture, duplicate_announces_do_not_qualify)
{
    start();
    rx(announce(k_master, 5));
    rx(announce(k_master, 6));
    rx(announce(k_master, 6));
    rx(announce(k_master, 5));
    EXPECT_EQ(port->state(), port_state::listening);
    EXPECT_EQ(port->statistics().duplicate_or_stale, 2U);
}

TEST_F(port_fixture, announce_limits_and_filters)
{
    cfg.max_steps_removed = 2;
    start();
    for (uint16_t i = 0; i < 4; ++i)
    {
        rx(announce(k_master, i)); // stepsRemoved 2 >= limit
    }
    EXPECT_EQ(port->statistics().announce_rejected, 4U);
    message wrong_domain = announce(k_other, 1);
    wrong_domain.hdr.domain = 3;
    rx(wrong_domain);
    message wrong_ts = announce(k_other, 2);
    wrong_ts.hdr.transport_specific = 1;
    rx(wrong_ts);
    message looped = announce(port_identity{k_me, 1}, 3);
    rx(looped);
    EXPECT_EQ(port->statistics().ignored, 3U);
    EXPECT_EQ(port->state(), port_state::listening);
}

TEST_F(port_fixture, foreign_table_is_bounded)
{
    start();
    for (uint8_t i = 0; i < 20; ++i)
    {
        port_identity p{clock_identity{{0x30, i, 0, 0, 0, 0, 0, 1}}, 1};
        rx(announce(p, 0));
    }
    EXPECT_EQ(port->statistics().foreign_table_full, 20U - ordinary_clock::k_max_foreign_masters);
    // Once the entries go stale, new senders can reuse them.
    clock.mono += 10 * k_s;
    rx(announce(k_other, 0));
    EXPECT_EQ(port->statistics().foreign_table_full, 20U - ordinary_clock::k_max_foreign_masters);
}

TEST_F(port_fixture, one_step_sync_with_e2e_delay_produces_observation)
{
    start();
    become_slave();
    complete_delay_exchange(10);
    EXPECT_TRUE(sink.observations.empty()) << "first Sync had no delay yet";
    const auto d = port->current_path_delay();
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d.value().mean, nanoseconds{1000});

    clock.mono += k_s / 4;
    const int64_t t2 = clock.mono;
    rx(sync_msg(11, false, t2 + k_offset - 1000 - 300, 300), t2);
    ASSERT_EQ(sink.observations.size(), 1U);
    const auto& o = sink.observations[0];
    EXPECT_EQ(o.local, monotonic_time{nanoseconds{t2}});
    EXPECT_EQ(o.reference, realtime_time{nanoseconds{t2 + k_offset - 37 * k_s}});
    EXPECT_EQ(o.stratum, 3);                    // 1 + stepsRemoved 2, time traceable
    EXPECT_EQ(o.root_error, nanoseconds{250});  // clockAccuracy 0x22
    EXPECT_EQ(port->state(), port_state::slave);
    EXPECT_TRUE(port->last_measurement().valid);
}

TEST_F(port_fixture, two_step_matching_in_either_order_and_mismatches)
{
    start();
    become_slave();
    complete_delay_exchange(1);
    const auto base = sink.observations.size();

    // Sync then Follow_Up.
    clock.mono += k_s;
    int64_t t2 = clock.mono;
    rx(sync_msg(2, true, 0, 100), t2);
    rx(follow_up(2, t2 + k_offset - 1000 - 300, 200));
    ASSERT_EQ(sink.observations.size(), base + 1);
    EXPECT_EQ(sink.observations.back().reference, realtime_time{nanoseconds{t2 + k_offset - 37 * k_s}});

    // Follow_Up before Sync (reordered by the network).
    clock.mono += k_s;
    t2 = clock.mono;
    rx(follow_up(3, t2 + k_offset - 1000));
    rx(sync_msg(3, true, 0), t2);
    ASSERT_EQ(sink.observations.size(), base + 2);
    EXPECT_EQ(sink.observations.back().reference, realtime_time{nanoseconds{t2 + k_offset - 37 * k_s}});

    // Follow_Up for another sequence replaces the pending Sync (mismatch counted).
    rx(sync_msg(4, true, 0), clock.mono);
    rx(follow_up(5, clock.mono + k_offset));
    EXPECT_EQ(port->statistics().followup_mismatch, 1U);
    rx(sync_msg(6, true, 0), clock.mono);
    EXPECT_EQ(port->statistics().sync_mismatch, 1U);
    EXPECT_EQ(sink.observations.size(), base + 2);
}

TEST_F(port_fixture, duplicate_and_old_syncs_dropped_restart_and_wrap_accepted)
{
    start();
    become_slave();
    complete_delay_exchange(0xFFFE);
    const auto base = sink.observations.size();
    rx(sync_msg(0xFFFF, false, clock.mono + k_offset - 1000));
    rx(sync_msg(0xFFFF, false, clock.mono + k_offset - 1000)); // duplicate
    rx(sync_msg(0xFFFD, false, clock.mono + k_offset - 1000)); // reordered, older
    rx(sync_msg(0x0000, false, clock.mono + k_offset - 1000)); // wrap
    EXPECT_EQ(sink.observations.size(), base + 2);
    EXPECT_EQ(port->statistics().duplicate_or_stale, 2U);
    rx(sync_msg(0x4000, false, clock.mono + k_offset - 1000)); // jump forward
    rx(sync_msg(0x0100, false, clock.mono + k_offset - 1000)); // far back: sender restart
    EXPECT_EQ(sink.observations.size(), base + 4);
}

TEST_F(port_fixture, messages_from_non_parent_and_wrong_state_ignored)
{
    start();
    rx(sync_msg(1, false, 1000));
    EXPECT_EQ(port->statistics().wrong_state, 1U);
    become_slave();
    message s = sync_msg(2, false, 1000);
    s.hdr.source = k_other;
    rx(s);
    EXPECT_EQ(port->statistics().not_from_parent, 1U);
    rx(delay_resp(0, 1000, port_identity{k_other.clock, 9}));
    EXPECT_EQ(port->statistics().delay_resp_unmatched, 1U);
    rx(delay_resp(77, 1000, port->identity())); // no such request
    EXPECT_EQ(port->statistics().delay_resp_unmatched, 2U);
    EXPECT_TRUE(sink.observations.empty());
}

TEST_F(port_fixture, malformed_and_unsupported_input_counted)
{
    start();
    const std::vector<uint8_t> junk{1, 2, 3};
    sync::transport_timestamp ts;
    tp.observer->on_receive(sync::endpoint{}, junk, ts);
    auto v = bytes(announce(k_master, 0));
    v[1] = 0x01; // PTPv1
    tp.observer->on_receive(sync::endpoint{}, v, ts);
    v = bytes(announce(k_master, 0));
    v[3] = 0x50; // length beyond datagram
    tp.observer->on_receive(sync::endpoint{}, v, ts);
    EXPECT_EQ(port->statistics().malformed, 2U);
    EXPECT_EQ(port->statistics().unsupported_version, 1U);
    message mgmt;
    mgmt.hdr.type = message_type::management;
    mgmt.hdr.source = k_master;
    rx(mgmt);
    EXPECT_EQ(port->statistics().rx[static_cast<size_t>(message_type::management)], 1U);
}

TEST_F(port_fixture, sync_without_timestamp_is_unusable_unless_fallback)
{
    start();
    become_slave();
    const auto v = bytes(sync_msg(1, false, 1000));
    tp.observer->on_receive(sync::endpoint{}, v, sync::transport_timestamp{});
    EXPECT_EQ(port->statistics().missing_timestamp, 1U);
    EXPECT_TRUE(tp.log.empty()) << "no Delay_Req without a usable Sync";
}

TEST_F(port_fixture, timestamp_fallback_uses_clock_reader_with_configured_uncertainty)
{
    cfg.timestamp_fallback = true;
    cfg.fallback_uncertainty = nanoseconds{123'000};
    start();
    become_slave();
    const auto v = bytes(sync_msg(1, false, clock.mono + 1000));
    tp.observer->on_receive(sync::endpoint{}, v, sync::transport_timestamp{});
    ASSERT_EQ(tp.log.size(), 1U);
    tp.observer->on_tx_complete(tp.log[0].token, errc::ok, sync::transport_timestamp{});
    message req;
    ASSERT_EQ(decode(tp.log[0].bytes, req), errc::ok);
    rx(delay_resp(req.hdr.sequence_id, clock.mono + 2000, port->identity()));
    ASSERT_TRUE(port->current_path_delay().has_value());
    EXPECT_EQ(port->current_path_delay().value().uncertainty, nanoseconds{123'000});
}

TEST_F(port_fixture, delay_request_failure_and_timeout)
{
    start();
    become_slave();
    tp.refuse = errc::would_block;
    rx(sync_msg(1, false, clock.mono));
    EXPECT_EQ(port->statistics().send_failures, 1U);
    tp.refuse = errc::ok;
    clock.mono += 2 * k_s;
    rx(sync_msg(2, false, clock.mono));
    ASSERT_EQ(tp.log.size(), 1U);
    // Completion reports failure: request dropped, a late response is unmatched.
    tp.observer->on_tx_complete(tp.log[0].token, errc::timeout, sync::transport_timestamp{});
    EXPECT_EQ(port->statistics().tx_failures, 1U);
    message req;
    ASSERT_EQ(decode(tp.log[0].bytes, req), errc::ok);
    rx(delay_resp(req.hdr.sequence_id, clock.mono, port->identity()));
    EXPECT_EQ(port->statistics().delay_resp_unmatched, 1U);
    // A request that never gets a response is pruned after delay_request_timeout.
    clock.mono += 2 * k_s;
    rx(sync_msg(3, false, clock.mono));
    ASSERT_EQ(tp.log.size(), 2U);
    EXPECT_LT(port->next_deadline(), monotonic_time{nanoseconds{clock.mono + 6 * k_s}});
    clock.mono += 6 * k_s;
    port->service();
    EXPECT_EQ(port->statistics().delay_timeouts, 1U);
}

TEST_F(port_fixture, announce_timeout_returns_slave_only_port_to_listening)
{
    start();
    become_slave();
    const monotonic_time d = port->next_deadline();
    clock.mono = d.time_since_epoch().count();
    port->service();
    EXPECT_EQ(port->state(), port_state::listening);
    EXPECT_EQ(port->statistics().announce_timeouts, 1U);
    EXPECT_FALSE(port->parent().has_value());
    EXPECT_EQ(sink.statuses.back(), sync::reference_status::unreachable);
}

TEST_F(port_fixture, synchronization_fault_from_discipline_recalibrates)
{
    start();
    become_slave();
    complete_delay_exchange(1);
    clock.mono += k_s;
    rx(sync_msg(2, false, clock.mono + k_offset - 1000));
    ASSERT_EQ(port->state(), port_state::slave);
    port->report_synchronization_fault();
    EXPECT_EQ(port->state(), port_state::uncalibrated);
    EXPECT_FALSE(port->current_path_delay().has_value());
}

TEST_F(port_fixture, transport_loss_faults_and_recovers)
{
    start();
    become_slave();
    tp.link = sync::transport_state::unavailable;
    tp.observer->on_transport_state(sync::transport_state::unavailable);
    EXPECT_EQ(port->state(), port_state::faulty);
    EXPECT_EQ(sink.statuses.back(), sync::reference_status::unreachable);
    rx(announce(k_master, 9)); // ignored while faulty
    EXPECT_EQ(port->statistics().rx[static_cast<size_t>(message_type::announce)], 3U);
    tp.link = sync::transport_state::available;
    tp.observer->on_transport_state(sync::transport_state::available);
    EXPECT_EQ(port->state(), port_state::listening);
    port->stop();
    EXPECT_EQ(tp.observer, nullptr);
    EXPECT_EQ(port->state(), port_state::disabled);
    EXPECT_EQ(sink.statuses.back(), sync::reference_status::inactive);
}

TEST_F(port_fixture, start_without_link_is_faulty)
{
    tp.link = sync::transport_state::unavailable;
    start();
    EXPECT_EQ(port->state(), port_state::faulty);
}

TEST_F(port_fixture, arb_timescale_reported_raw_and_untrusted)
{
    start();
    for (uint16_t i = 0; i < 3; ++i)
    {
        message a = announce(k_master, i);
        a.hdr.flags = 0; // ARB timescale, nothing valid
        rx(a);
        clock.mono += k_s;
    }
    complete_delay_exchange(1);
    clock.mono += k_s;
    const int64_t t2 = clock.mono;
    rx(sync_msg(2, false, t2 + k_offset - 1000), t2);
    ASSERT_EQ(sink.observations.size(), 1U);
    const auto& o = sink.observations[0];
    EXPECT_EQ(o.reference, realtime_time{nanoseconds{t2 + k_offset}});
    EXPECT_EQ(o.trust, trust_level::untrusted);
    EXPECT_FALSE(o.tai_offset_valid);
    EXPECT_EQ(o.stratum, 15);
}

TEST_F(port_fixture, master_answers_delay_requests_and_sends_two_step_sync)
{
    cfg.slave_only = false;
    cfg.priority1 = 1;
    clock.q.tai_offset_valid = true;
    clock.q.tai_offset_s = 37;
    start();
    clock.mono += 3 * k_s + 1;
    port->service();
    ASSERT_EQ(port->state(), port_state::master);
    port->service(); // announce due immediately on entering MASTER
    ASSERT_FALSE(tp.log.empty());
    message a;
    ASSERT_EQ(decode(tp.log.back().bytes, a), errc::ok);
    EXPECT_EQ(a.hdr.type, message_type::announce);
    EXPECT_EQ(a.announce.current_utc_offset, 37);
    EXPECT_TRUE(a.hdr.has(flag::ptp_timescale | flag::utc_offset_valid));
    EXPECT_EQ(tp.log.back().to.port, k_general_udp_port);

    // Delay_Req from a slave.
    message req;
    req.hdr.type = message_type::delay_req;
    req.hdr.source = k_other;
    req.hdr.sequence_id = 42;
    req.hdr.correction = time_interval{0x12345};
    rx(req, 5 * k_s);
    message resp;
    ASSERT_EQ(decode(tp.log.back().bytes, resp), errc::ok);
    ASSERT_EQ(resp.hdr.type, message_type::delay_resp);
    EXPECT_EQ(resp.hdr.sequence_id, 42);
    EXPECT_EQ(resp.port, k_other);
    EXPECT_EQ(resp.hdr.correction, time_interval{0x12345});
    EXPECT_EQ(resp.timestamp.to_ns().value(), nanoseconds{5 * k_s + clock.realtime_offset + 37 * k_s});

    // Sync then Follow_Up carrying the transmit timestamp.
    clock.mono += 2 * k_s;
    port->service();
    size_t i = tp.log.size();
    while (i > 0)
    {
        --i;
        message m;
        ASSERT_EQ(decode(tp.log[i].bytes, m), errc::ok);
        if (m.hdr.type == message_type::sync)
        {
            EXPECT_TRUE(m.hdr.has(flag::two_step));
            EXPECT_TRUE(tp.log[i].want_ts);
            sync::transport_timestamp ts;
            ts.kind = sync::timestamp_kind::software;
            ts.value = nanoseconds{7 * k_s};
            tp.observer->on_tx_complete(tp.log[i].token, errc::ok, ts);
            message f;
            ASSERT_EQ(decode(tp.log.back().bytes, f), errc::ok);
            EXPECT_EQ(f.hdr.type, message_type::follow_up);
            EXPECT_EQ(f.hdr.sequence_id, m.hdr.sequence_id);
            EXPECT_EQ(f.timestamp.to_ns().value(), nanoseconds{7 * k_s + clock.realtime_offset + 37 * k_s});
            break;
        }
    }
    EXPECT_GT(port->statistics().tx[static_cast<size_t>(message_type::sync)], 0U);
}

} // namespace
} // namespace chronos::ptp
