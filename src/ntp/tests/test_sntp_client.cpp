// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/sntp_client.hpp"

#include "ntp_test_support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>

namespace chronos::ntp
{
namespace
{

using namespace test;

constexpr int64_t k_2026 = 1'767'225'600;
const sync::endpoint k_server = sync::endpoint::ipv4(192, 0, 2, 1, k_port);

class counting_notifier final : public service_notifier
{
public:
    void notify_service_due() noexcept override
    {
        ++calls;
    }
    int calls{0};
};

class sntp_fixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        clock.realtime_offset = seconds{k_2026} - seconds{1000}; // local realtime == true time
        cfg.address = k_server;
        cfg.id = 11;
        cfg.min_poll = 6;
        cfg.max_poll = 10;
    }

    void start(client_options opts = {})
    {
        ASSERT_EQ(client.configure(cfg, opts), errc::ok);
        ASSERT_EQ(client.attach(transport), errc::ok);
    }

    /// True server UTC for local monotonic instant @p t (server offset from the local clock).
    realtime_time server_time(monotonic_time t) const
    {
        return clock.to_realtime(t) + server_offset;
    }

    /// One complete exchange: service() sends, the reply arrives after @p rtt.
    std::vector<uint8_t> reply_for_last(nanoseconds rtt, response_spec spec = {})
    {
        const auto& req = transport.sends.back().payload;
        const monotonic_time t1 = clock.mono;
        spec.t2 = server_time(t1 + rtt / 2 - microseconds{50});
        spec.t3 = server_time(t1 + rtt / 2 + microseconds{50});
        return make_response(req, spec);
    }

    void exchange(nanoseconds rtt = milliseconds{20}, response_spec spec = {})
    {
        ASSERT_NE(client.service(), monotonic_time::max());
        ASSERT_FALSE(transport.sends.empty());
        const std::vector<uint8_t> resp = reply_for_last(rtt, spec);
        clock.advance(rtt);
        transport.deliver(k_server, resp);
    }

    manual_clock clock;
    test_random rng;
    recording_sink sink;
    fake_transport transport;
    sntp_client client{clock, rng, sink};
    server_config cfg;
    nanoseconds server_offset{milliseconds{37}};
};

TEST_F(sntp_fixture, request_is_data_minimised)
{
    start();
    const monotonic_time next = client.service();
    ASSERT_EQ(transport.sends.size(), 1U);
    const auto& p = transport.sends[0].payload;
    ASSERT_EQ(p.size(), k_header_size);
    EXPECT_EQ(transport.sends[0].destination, k_server);
    EXPECT_EQ(p[0], 0x23);
    EXPECT_EQ(p[1], 0);    // stratum
    EXPECT_EQ(p[2], 6);    // poll
    EXPECT_EQ(p[3], 0x20); // precision
    for (size_t i = 4; i < 40; ++i)
    {
        EXPECT_EQ(p[i], 0) << i;
    }
    uint64_t xmt = 0;
    for (size_t i = 40; i < 48; ++i)
    {
        xmt = (xmt << 8U) | p[i];
    }
    EXPECT_NE(xmt, 0U);
    EXPECT_EQ(next, clock.mono + seconds{64});
}

TEST_F(sntp_fixture, transmit_cookies_are_unpredictable_per_request)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    clock.advance(seconds{64});
    ASSERT_GE(client.service(), clock.mono);
    ASSERT_EQ(transport.sends.size(), 2U);
    EXPECT_NE(std::vector<uint8_t>(transport.sends[0].payload.begin() + 40,
                                   transport.sends[0].payload.end()),
              std::vector<uint8_t>(transport.sends[1].payload.begin() + 40,
                                   transport.sends[1].payload.end()));
}

TEST_F(sntp_fixture, valid_response_produces_one_honest_observation)
{
    start();
    const monotonic_time t1 = clock.mono;
    exchange(milliseconds{20});
    ASSERT_EQ(sink.observations.size(), 1U);
    const sync::time_observation& o = sink.observations[0];
    EXPECT_EQ(o.source, 11);
    EXPECT_EQ(o.kind, sync::reference_kind::sntp);
    EXPECT_EQ(o.trust, trust_level::unauthenticated);
    EXPECT_EQ(o.local, t1 + milliseconds{10});
    // Reference equals true server time at the midpoint within wire rounding.
    EXPECT_LE(std::abs((o.reference - server_time(o.local)).count()), 2);
    EXPECT_EQ(o.delay, microseconds{19'900});
    // uncertainty = delay/2 + (2^-20 + 2^-20 + PHI * 20 ms)
    EXPECT_EQ(o.uncertainty, microseconds{9'950} + nanoseconds{954 + 954 + 300});
    EXPECT_GE(o.root_error, milliseconds{5} + milliseconds{20});
    EXPECT_EQ(o.stratum, 2);
    EXPECT_EQ(o.leap, leap_indicator::none);
    EXPECT_EQ(sink.last_status(11), sync::reference_status::reachable);
    EXPECT_EQ(client.association().stats().accepted, 1U);
    EXPECT_EQ(client.association().reach(), 1U);
}

TEST_F(sntp_fixture, unset_local_realtime_does_not_matter)
{
    clock.q.state = sync_state::uninitialised;
    clock.realtime_offset = nanoseconds{0}; // local realtime reads 1970
    server_offset = seconds{k_2026} + milliseconds{37};
    start();
    exchange();
    ASSERT_EQ(sink.observations.size(), 1U);
    const sync::time_observation& o = sink.observations[0];
    EXPECT_LE(std::abs((o.reference - realtime_time{o.local.time_since_epoch() + server_offset})
                           .count()),
              2);
}

TEST_F(sntp_fixture, replayed_response_is_rejected)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    const std::vector<uint8_t> resp = reply_for_last(milliseconds{10});
    clock.advance(milliseconds{10});
    transport.deliver(k_server, resp);
    transport.deliver(k_server, resp);
    EXPECT_EQ(sink.observations.size(), 1U);
    EXPECT_EQ(client.association().stats().unsolicited, 1U);

    // Same packet replayed after the next request: origin no longer matches -> bogus. Also its
    // transmit timestamp duplicates the last accepted one.
    clock.advance(seconds{64});
    ASSERT_GE(client.service(), clock.mono);
    transport.deliver(k_server, resp);
    EXPECT_EQ(sink.observations.size(), 1U);
    EXPECT_EQ(client.association().stats().duplicate, 1U);
}

TEST_F(sntp_fixture, bogus_origin_does_not_block_the_genuine_reply)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    response_spec forged;
    forged.echo_origin = false;
    const std::vector<uint8_t> spoof = reply_for_last(milliseconds{10}, forged);
    const std::vector<uint8_t> genuine = reply_for_last(milliseconds{10});
    clock.advance(milliseconds{10});
    transport.deliver(k_server, spoof);
    EXPECT_TRUE(sink.observations.empty());
    EXPECT_EQ(client.association().stats().bogus_origin, 1U);
    transport.deliver(k_server, genuine);
    EXPECT_EQ(sink.observations.size(), 1U);
}

TEST_F(sntp_fixture, packets_from_other_addresses_are_ignored)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    const std::vector<uint8_t> resp = reply_for_last(milliseconds{10});
    transport.deliver(sync::endpoint::ipv4(192, 0, 2, 99, k_port), resp);
    transport.deliver(sync::endpoint::ipv4(192, 0, 2, 1, 1234), resp);
    EXPECT_TRUE(sink.observations.empty());
    EXPECT_EQ(client.stats().unmatched, 2U);
    EXPECT_TRUE(client.association().request_outstanding());
}

TEST_F(sntp_fixture, malformed_and_wrong_mode_packets_are_rejected)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    std::vector<uint8_t> resp = reply_for_last(milliseconds{10});
    ASSERT_EQ(resp.size(), 48U);
    transport.deliver(k_server, std::span<const uint8_t>{resp.data(), 47});
    EXPECT_EQ(client.stats().malformed, 1U);
    // Fixed-size copies: GCC's -Wnull-dereference cannot see through std::vector copies.
    std::array<uint8_t, 48> wrong{};
    std::copy_n(resp.begin(), wrong.size(), wrong.begin());
    wrong[0] = static_cast<uint8_t>((wrong[0] & 0xF8U) | 3U); // client mode
    transport.deliver(k_server, std::span<const uint8_t>{wrong});
    std::array<uint8_t, 48> v5{};
    std::copy_n(resp.begin(), v5.size(), v5.begin());
    v5[0] = static_cast<uint8_t>((v5[0] & 0xC7U) | (5U << 3U));
    transport.deliver(k_server, std::span<const uint8_t>{v5});
    std::vector<uint8_t> zero_xmt = resp;
    std::fill(zero_xmt.begin() + 40, zero_xmt.end(), 0);
    transport.deliver(k_server, zero_xmt);
    EXPECT_TRUE(sink.observations.empty());
    transport.deliver(k_server, resp);
    EXPECT_EQ(sink.observations.size(), 1U);
}

TEST_F(sntp_fixture, ntpv3_server_is_accepted)
{
    start();
    response_spec v3;
    v3.version = 3;
    exchange(milliseconds{10}, v3);
    EXPECT_EQ(sink.observations.size(), 1U);
}

TEST_F(sntp_fixture, unsynchronised_server_is_reported_not_used)
{
    start();
    response_spec unsync;
    unsync.leap = leap_indicator::unknown;
    unsync.stratum = 16;
    exchange(milliseconds{10}, unsync);
    EXPECT_TRUE(sink.observations.empty());
    EXPECT_EQ(sink.last_status(11), sync::reference_status::unsynchronised);
    EXPECT_EQ(client.association().reach(), 0U);
}

std::vector<uint8_t> kod(std::span<const uint8_t> request, uint32_t code, int8_t poll = 0,
                         bool echo = true)
{
    response_spec s;
    s.stratum = 0;
    s.reference_id = code;
    s.leap = leap_indicator::unknown;
    s.poll = poll;
    s.echo_origin = echo;
    return make_response(request, s);
}

TEST_F(sntp_fixture, kod_deny_and_rstr_stop_the_association)
{
    for (const uint32_t code : {kiss::deny, kiss::rstr})
    {
        fake_transport t;
        recording_sink s;
        sntp_client c{clock, rng, s};
        ASSERT_EQ(c.configure(cfg), errc::ok);
        ASSERT_EQ(c.attach(t), errc::ok);
        ASSERT_NE(c.service(), monotonic_time::max());
        t.deliver(k_server, kod(t.sends.back().payload, code));
        EXPECT_EQ(c.association().state(), peer_state::denied);
        EXPECT_EQ(s.last_status(11), sync::reference_status::denied);
        clock.advance(seconds{100'000});
        EXPECT_EQ(c.service(), monotonic_time::max());
        EXPECT_EQ(t.sends.size(), 1U);
        // An explicit restart resumes polling.
        c.restart();
        EXPECT_NE(c.service(), monotonic_time::max());
        EXPECT_EQ(t.sends.size(), 2U);
    }
}

TEST_F(sntp_fixture, kod_without_valid_origin_is_ignored)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    transport.deliver(k_server, kod(transport.sends.back().payload, kiss::deny, 0, false));
    EXPECT_EQ(client.association().state(), peer_state::active);
    EXPECT_EQ(client.association().stats().kod_deny, 0U);
}

TEST_F(sntp_fixture, kod_rate_backs_off_with_bounded_poll)
{
    start();
    int8_t previous = client.association().poll_exponent();
    for (int i = 0; i < 12; ++i)
    {
        ASSERT_NE(client.service(), monotonic_time::max());
        transport.deliver(k_server, kod(transport.sends.back().payload, kiss::rate));
        const int8_t now_poll = client.association().poll_exponent();
        EXPECT_GE(now_poll, previous);
        EXPECT_LE(now_poll, k_max_rate_poll);
        if (previous < k_max_rate_poll)
        {
            EXPECT_GT(now_poll, previous);
        }
        previous = now_poll;
        EXPECT_EQ(sink.last_status(11), sync::reference_status::rate_limited);
        // The next request is not due before the new interval.
        EXPECT_EQ(client.service(), clock.mono + log2_to_ns(now_poll));
        clock.advance(log2_to_ns(now_poll));
    }
    EXPECT_EQ(previous, k_max_rate_poll);
    // A huge server poll value is not obeyed beyond the RFC 8633 ceiling.
    ASSERT_GE(client.service(), clock.mono);
    transport.deliver(k_server, kod(transport.sends.back().payload, kiss::rate, 30));
    EXPECT_EQ(client.association().poll_exponent(), k_max_rate_poll);
    // A normal reply clears the rate-limited status but the RATE floor stays.
    clock.advance(log2_to_ns(k_max_rate_poll));
    exchange();
    EXPECT_EQ(sink.last_status(11), sync::reference_status::reachable);
    EXPECT_EQ(client.association().poll_exponent(), k_max_rate_poll);
}

TEST_F(sntp_fixture, unknown_kiss_codes_are_ignored)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    transport.deliver(k_server, kod(transport.sends.back().payload, ascii_id("XFOO")));
    transport.deliver(k_server, kod(transport.sends.back().payload, ascii_id("INIT")));
    EXPECT_EQ(client.association().state(), peer_state::active);
    EXPECT_EQ(client.association().stats().kod_other, 1U); // second is unsolicited
}

TEST_F(sntp_fixture, unreachable_after_eight_polls_then_backoff_after_unreach_limit)
{
    start();
    for (int i = 0; i < 8; ++i)
    {
        const monotonic_time next = client.service();
        clock.mono = next;
    }
    EXPECT_EQ(sink.last_status(11), sync::reference_status::unreachable);
    // Poll stays at min_poll until UNREACH polls went unanswered, then doubles to max_poll.
    for (int i = 8; i < k_unreach_limit; ++i)
    {
        EXPECT_EQ(client.association().poll_exponent(), 6);
        clock.mono = client.service();
    }
    int8_t last = client.association().poll_exponent();
    for (int i = 0; i < 10; ++i)
    {
        const monotonic_time before = clock.mono;
        const monotonic_time next = client.service();
        const int8_t p = client.association().poll_exponent();
        EXPECT_LE(p, 10);
        EXPECT_GE(p, last);
        EXPECT_EQ(next - before, log2_to_ns(p));
        last = p;
        clock.mono = next;
    }
    EXPECT_EQ(last, 10);
    // Reachable again: poll returns to the target on the next poll.
    exchange();
    clock.mono = client.service();
    ASSERT_NE(client.service(), monotonic_time::max());
    EXPECT_EQ(client.association().poll_exponent(), 6);
}

TEST_F(sntp_fixture, initial_burst_sends_eight_requests_two_seconds_apart)
{
    cfg.initial_burst = true;
    start();
    std::vector<monotonic_time> times;
    for (int i = 0; i < 8; ++i)
    {
        times.push_back(clock.mono);
        clock.mono = client.service();
    }
    ASSERT_EQ(transport.sends.size(), 8U);
    for (size_t i = 1; i < times.size(); ++i)
    {
        EXPECT_EQ(times[i] - times[i - 1], seconds{2});
    }
    EXPECT_EQ(clock.mono - times.back(), seconds{64});
}

TEST_F(sntp_fixture, null_transport_never_polls)
{
    sync::null_transport none;
    ASSERT_EQ(client.configure(cfg), errc::ok);
    ASSERT_EQ(client.attach(none), errc::ok);
    for (int i = 0; i < 100; ++i)
    {
        EXPECT_EQ(client.service(), monotonic_time::max());
        clock.advance(seconds{1000});
    }
    EXPECT_EQ(client.association().stats().requests, 0U);
    EXPECT_EQ(sink.last_status(11), sync::reference_status::unreachable);
    client.detach();
    EXPECT_EQ(sink.last_status(11), sync::reference_status::inactive);
}

TEST_F(sntp_fixture, transport_loss_and_recovery)
{
    counting_notifier notifier;
    client_options opts;
    opts.notifier = &notifier;
    start(opts);
    ASSERT_GE(client.service(), clock.mono);
    const std::vector<uint8_t> late = reply_for_last(milliseconds{5});
    transport.set_state(sync::transport_state::unavailable);
    EXPECT_EQ(sink.last_status(11), sync::reference_status::unreachable);
    EXPECT_EQ(client.service(), monotonic_time::max());
    // A reply to the forgotten request is not used.
    transport.deliver(k_server, late);
    EXPECT_TRUE(sink.observations.empty());
    clock.advance(seconds{500});
    transport.set_state(sync::transport_state::available);
    EXPECT_EQ(notifier.calls, 1);
    const size_t before = transport.sends.size();
    EXPECT_NE(client.service(), monotonic_time::max());
    EXPECT_EQ(transport.sends.size(), before + 1U);
}

TEST_F(sntp_fixture, send_unavailable_suspends_without_consuming_a_poll)
{
    start();
    transport.current = sync::transport_state::failed; // adapter fails without a callback
    EXPECT_EQ(client.service(), monotonic_time::max());
    EXPECT_EQ(client.stats().send_unavailable, 1U);
    EXPECT_EQ(client.association().stats().requests, 0U);
    EXPECT_EQ(client.service(), monotonic_time::max());
    EXPECT_EQ(client.stats().send_unavailable, 1U); // no retry loop
}

TEST_F(sntp_fixture, full_queue_counts_as_lost_poll_without_busy_retry)
{
    start();
    transport.send_result = errc::would_block;
    const monotonic_time next = client.service();
    EXPECT_EQ(next, clock.mono + seconds{64});
    EXPECT_EQ(client.service(), next); // nothing due: no resend
    EXPECT_EQ(client.stats().send_would_block, 1U);
    EXPECT_FALSE(client.association().request_outstanding());
}

TEST_F(sntp_fixture, failed_transmission_discards_the_request)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    const std::vector<uint8_t> resp = reply_for_last(milliseconds{5});
    transport.complete(transport.sends.back().token, errc::timeout);
    transport.deliver(k_server, resp);
    EXPECT_TRUE(sink.observations.empty());
}

TEST_F(sntp_fixture, transmit_timestamp_refines_t1)
{
    start();
    const monotonic_time t1 = clock.mono;
    ASSERT_GE(client.service(), clock.mono);
    sync::transport_timestamp ts;
    ts.kind = sync::timestamp_kind::software;
    ts.value = (t1 + milliseconds{2}).time_since_epoch();
    transport.complete(transport.sends.back().token, errc::ok, ts);
    response_spec spec;
    spec.t2 = server_time(t1 + milliseconds{6});
    spec.t3 = spec.t2;
    const std::vector<uint8_t> resp = make_response(transport.sends.back().payload, spec);
    sync::transport_timestamp rx;
    rx.kind = sync::timestamp_kind::software;
    rx.value = (t1 + milliseconds{10}).time_since_epoch();
    clock.advance(milliseconds{50}); // processing latency must not matter with rx timestamps
    transport.deliver(k_server, resp, rx);
    ASSERT_EQ(sink.observations.size(), 1U);
    EXPECT_EQ(sink.observations[0].delay, milliseconds{8});
    EXPECT_EQ(sink.observations[0].local, t1 + milliseconds{6});
}

TEST_F(sntp_fixture, detach_cancels_and_goes_inactive)
{
    start();
    ASSERT_GE(client.service(), clock.mono);
    const uint32_t token = transport.sends.back().token;
    client.detach();
    ASSERT_EQ(transport.cancelled.size(), 1U);
    EXPECT_EQ(transport.cancelled[0], token);
    EXPECT_EQ(transport.observer, nullptr);
    EXPECT_EQ(sink.last_status(11), sync::reference_status::inactive);
    EXPECT_EQ(client.service(), monotonic_time::max());
    // Re-attach works.
    EXPECT_EQ(client.attach(transport), errc::ok);
    EXPECT_NE(client.service(), monotonic_time::max());
}

TEST_F(sntp_fixture, attach_contract)
{
    EXPECT_EQ(client.attach(transport), errc::invalid_state); // not configured
    ASSERT_EQ(client.configure(cfg), errc::ok);
    recording_sink s2;
    sntp_client other{clock, rng, s2};
    ASSERT_EQ(other.configure(cfg), errc::ok);
    ASSERT_EQ(other.attach(transport), errc::ok);
    EXPECT_EQ(client.attach(transport), errc::busy);
    EXPECT_EQ(other.attach(transport), errc::busy);
    EXPECT_EQ(other.configure(cfg), errc::invalid_state);
}

TEST_F(sntp_fixture, configuration_is_validated)
{
    server_config bad = cfg;
    bad.min_poll = 3; // below the RFC 4330 15 s floor
    EXPECT_EQ(client.configure(bad), errc::invalid_argument);
    bad = cfg;
    bad.max_poll = 18;
    EXPECT_EQ(client.configure(bad), errc::invalid_argument);
    bad = cfg;
    bad.min_poll = 9;
    bad.max_poll = 8;
    EXPECT_EQ(client.configure(bad), errc::invalid_argument);
    bad = cfg;
    bad.key_id = 7; // no MAC provider
    EXPECT_EQ(client.configure(bad), errc::invalid_argument);
    bad = cfg;
    bad.address = sync::endpoint{};
    EXPECT_EQ(client.configure(bad), errc::invalid_argument);
}

TEST_F(sntp_fixture, entropy_failure_sends_nothing)
{
    start();
    rng.fail = true;
    const monotonic_time next = client.service();
    EXPECT_TRUE(transport.sends.empty());
    EXPECT_EQ(next, clock.mono + seconds{64});
    rng.fail = false;
}

// ── symmetric-key authentication ────────────────────────────────

TEST_F(sntp_fixture, mac_authenticated_exchange)
{
    toy_mac macs;
    client_options opts;
    opts.macs = &macs;
    cfg.key_id = 7;
    start(opts);
    ASSERT_GE(client.service(), clock.mono);
    const auto& req = transport.sends.back().payload;
    ASSERT_EQ(req.size(), k_header_size + 20);
    EXPECT_EQ(load_be32(req.data() + k_header_size), 7U);

    std::vector<uint8_t> no_mac = reply_for_last(milliseconds{5});
    std::vector<uint8_t> bad_mac = no_mac;
    append_mac(bad_mac, macs, 7);
    bad_mac.back() ^= 1U;
    std::vector<uint8_t> nak = no_mac;
    nak.resize(nak.size() + 4, 0);
    std::vector<uint8_t> other_key = no_mac;
    append_mac(other_key, macs, 9);
    std::vector<uint8_t> good = no_mac;
    append_mac(good, macs, 7);

    clock.advance(milliseconds{5});
    for (const auto* p : {&no_mac, &bad_mac, &nak, &other_key})
    {
        transport.deliver(k_server, *p);
    }
    EXPECT_TRUE(sink.observations.empty());
    EXPECT_EQ(client.association().stats().auth_failed, 4U);
    transport.deliver(k_server, good);
    ASSERT_EQ(sink.observations.size(), 1U);
    EXPECT_EQ(sink.observations[0].trust, trust_level::authenticated);
}

TEST_F(sntp_fixture, unknown_key_stops_the_association)
{
    toy_mac macs;
    client_options opts;
    opts.macs = &macs;
    cfg.key_id = 8; // not provisioned
    start(opts);
    EXPECT_EQ(client.service(), monotonic_time::max());
    EXPECT_TRUE(transport.sends.empty());
    EXPECT_EQ(client.association().state(), peer_state::misconfigured);
    EXPECT_EQ(sink.last_status(11), sync::reference_status::invalid);
}

} // namespace
} // namespace chronos::ntp
