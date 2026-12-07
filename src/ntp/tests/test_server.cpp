// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy

#include "chronos/ntp/server.hpp"
#include "chronos/ntp/sntp_client.hpp"

#include "ntp_test_support.hpp"

#include <gtest/gtest.h>

namespace chronos::ntp
{
namespace
{

using namespace test;

constexpr int64_t k_2026 = 1'767'225'600;
const sync::endpoint k_client = sync::endpoint::ipv4(198, 51, 100, 7, 40000);

std::vector<uint8_t> request(uint8_t version = 4, mode m = mode::client, uint64_t xmt = 0xABCDEF,
                             int8_t poll = 6)
{
    header h;
    h.version = version;
    h.mode = m;
    h.poll = poll;
    h.transmit = timestamp64{xmt};
    std::vector<uint8_t> out(k_header_size);
    EXPECT_EQ(encode_header(h, out), errc::ok);
    return out;
}

class server_fixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        clock.realtime_offset = seconds{k_2026} - seconds{1000};
        clock.q.state = sync_state::synchronised;
        clock.q.leap = leap_indicator::none;
        clock.q.max_error = microseconds{500};
        info.stratum = 2;
        info.reference_id = 0xC0000201;
        info.root_delay = milliseconds{3};
        info.root_dispersion = milliseconds{1};
        info.reference_time = clock.realtime_now() - seconds{30};
        engine.set_info(info);
        engine.set_options(opts);
    }

    header answer(std::span<const uint8_t> req, size_t expect_len = k_header_size)
    {
        reply_len = engine.handle(k_client, req, clock.mono, reply);
        EXPECT_EQ(reply_len, expect_len);
        const result<header> h = decode_header(std::span<const uint8_t>{reply.data(), reply_len});
        return h ? h.value() : header{};
    }

    manual_clock clock;
    std::array<rate_entry, 4> table{};
    server_engine engine{clock, table};
    server_info info;
    server_options opts;
    std::array<uint8_t, 128> reply{};
    size_t reply_len{0};
};

TEST_F(server_fixture, synchronised_reply_carries_clock_state)
{
    const auto req = request(4, mode::client, 0x1122334455667788ULL, 7);
    clock.advance(milliseconds{1});
    const header h = answer(req);
    EXPECT_EQ(h.mode, mode::server);
    EXPECT_EQ(h.version, 4);
    EXPECT_EQ(h.leap, leap_indicator::none);
    EXPECT_EQ(h.stratum, 2);
    EXPECT_EQ(h.poll, 7);
    EXPECT_EQ(h.precision, -20);
    EXPECT_EQ(h.reference_id, 0xC0000201U);
    EXPECT_EQ(h.origin.raw, 0x1122334455667788ULL);
    EXPECT_EQ(h.receive, from_realtime(clock.realtime_now()));
    EXPECT_EQ(h.transmit, from_realtime(clock.realtime_now()));
    EXPECT_EQ(h.reference, from_realtime(info.reference_time));
    EXPECT_GE(h.root_delay.to_ns(), milliseconds{3});
    EXPECT_GE(h.root_dispersion.to_ns(), microseconds{1500});
    EXPECT_LE(h.root_dispersion.to_ns(), microseconds{1500} + microseconds{16});
}

TEST_F(server_fixture, leap_and_version_are_propagated)
{
    clock.q.leap = leap_indicator::insert;
    const header h = answer(request(3));
    EXPECT_EQ(h.leap, leap_indicator::insert);
    EXPECT_EQ(h.version, 3);
}

TEST_F(server_fixture, unsynchronised_is_honest)
{
    for (const sync_state s : {sync_state::uninitialised, sync_state::unsynchronised,
                               sync_state::acquiring, sync_state::faulted})
    {
        clock.q.state = s;
        engine.clear_rate_table();
        const header h = answer(request());
        EXPECT_EQ(h.leap, leap_indicator::unknown);
        EXPECT_EQ(h.stratum, 16);
        EXPECT_EQ(h.reference_id, 0U);
        EXPECT_FALSE(h.is_kiss_of_death());
    }
    clock.q.state = sync_state::synchronised;
    clock.q.max_error = nanoseconds::max();
    EXPECT_EQ(answer(request()).stratum, 16);
    clock.q.max_error = microseconds{1};
    info.stratum = 0;
    engine.set_info(info);
    EXPECT_EQ(answer(request()).stratum, 16);
}

TEST_F(server_fixture, non_requests_are_dropped)
{
    for (const mode m : {mode::server, mode::symmetric_active, mode::broadcast, mode::control,
                         mode::reserved})
    {
        EXPECT_EQ(engine.handle(k_client, request(4, m), clock.mono, reply), 0U);
    }
    EXPECT_EQ(engine.handle(k_client, request(0), clock.mono, reply), 0U);
    EXPECT_EQ(engine.handle(k_client, request(5), clock.mono, reply), 0U);
    std::vector<uint8_t> shorty(40);
    EXPECT_EQ(engine.handle(k_client, shorty, clock.mono, reply), 0U);
    std::array<uint8_t, 8> small{};
    EXPECT_EQ(engine.handle(k_client, request(), clock.mono, small), 0U);
    EXPECT_EQ(engine.stats().answered, 0U);
}

TEST_F(server_fixture, unknown_extension_fields_are_ignored_and_reply_is_not_larger)
{
    auto req = request();
    size_t len = req.size();
    req.resize(req.size() + 32);
    const std::array<uint8_t, 4> body{1, 2, 3, 4};
    ASSERT_EQ(append_extension(req, len, 0x7777, body, k_min_last_extension_size), errc::ok);
    req.resize(len);
    const header h = answer(req);
    EXPECT_EQ(h.stratum, 2);
    EXPECT_LE(reply_len, req.size());
}

TEST_F(server_fixture, rate_limit_sends_one_kod_then_drops_then_recovers)
{
    opts.rate.mean_interval = seconds{2};
    opts.rate.burst = 3;
    opts.rate.kod_interval = seconds{16};
    engine.set_options(opts);
    const auto req = request(4, mode::client, 0x55);
    for (int i = 0; i < 3; ++i)
    {
        EXPECT_EQ(answer(req).stratum, 2) << i;
    }
    const header kod = answer(req);
    EXPECT_TRUE(kod.is_kiss_of_death());
    EXPECT_EQ(kod.reference_id, kiss::rate);
    EXPECT_EQ(kod.origin.raw, 0x55U);
    EXPECT_EQ(engine.handle(k_client, req, clock.mono, reply), 0U);
    EXPECT_EQ(engine.stats().kod_sent, 1U);
    // Another source is unaffected.
    EXPECT_NE(engine.handle(sync::endpoint::ipv4(198, 51, 100, 8, 1), req, clock.mono, reply),
              0U);
    clock.advance(seconds{60});
    EXPECT_EQ(answer(req).stratum, 2);
}

TEST_F(server_fixture, rate_table_is_bounded_with_lru_eviction)
{
    const auto req = request();
    for (uint8_t i = 0; i < 10; ++i)
    {
        clock.advance(milliseconds{1});
        EXPECT_NE(engine.handle(sync::endpoint::ipv4(203, 0, 113, i, 123), req, clock.mono, reply),
                  0U);
    }
    EXPECT_EQ(engine.stats().evictions, 6U);
}

TEST_F(server_fixture, mac_requests_are_signed_or_nakked)
{
    toy_mac macs;
    opts.macs = &macs;
    engine.set_options(opts);
    auto req = request();
    append_mac(req, macs, 7);
    answer(req, k_header_size + 4 + 16);
    EXPECT_EQ(load_be32(reply.data() + k_header_size), 7U);
    std::vector<uint8_t> expect(16);
    ASSERT_EQ(macs.compute(7, std::span<const uint8_t>{reply.data(), k_header_size}, expect),
              errc::ok);
    EXPECT_TRUE(std::equal(expect.begin(), expect.end(), reply.begin() + k_header_size + 4));

    auto bad = req;
    bad.back() ^= 1U;
    answer(bad, k_header_size + 4);
    EXPECT_EQ(load_be32(reply.data() + k_header_size), 0U);

    auto unknown = request();
    append_mac(unknown, macs, 9);
    store_be32(unknown.data() + k_header_size, 8); // 20-octet digest but key 8 is unknown
    answer(unknown, k_header_size + 4);
    EXPECT_EQ(engine.stats().crypto_nak, 2U);
    EXPECT_EQ(engine.stats().authenticated, 1U);

    auto nak = request();
    nak.resize(nak.size() + 4);
    EXPECT_EQ(engine.handle(k_client, nak, clock.mono, reply), 0U);
}

TEST_F(server_fixture, chronos_client_accepts_chronos_server)
{
    // End to end through fake transports: SNTP client <-> ntp_server.
    test_random rng;
    recording_sink sink;
    fake_transport client_side;
    fake_transport server_side;
    sntp_client client{clock, rng, sink};
    ntp_server<8> server{clock};
    server.set_info(info);
    server_config cfg;
    cfg.address = sync::endpoint::ipv4(192, 0, 2, 1, k_port);
    cfg.id = 5;
    ASSERT_EQ(client.configure(cfg), errc::ok);
    ASSERT_EQ(client.attach(client_side), errc::ok);
    ASSERT_EQ(server.attach(server_side), errc::ok);
    ASSERT_NE(client.service(), monotonic_time::max());
    ASSERT_EQ(client_side.sends.size(), 1U);
    clock.advance(milliseconds{5});
    server_side.deliver(k_client, client_side.sends[0].payload);
    ASSERT_EQ(server_side.sends.size(), 1U);
    EXPECT_EQ(server_side.sends[0].destination, k_client);
    clock.advance(milliseconds{5});
    client_side.deliver(cfg.address, server_side.sends[0].payload);
    ASSERT_EQ(sink.observations.size(), 1U);
    const sync::time_observation& o = sink.observations[0];
    EXPECT_EQ(o.stratum, 2);
    EXPECT_LE(std::abs((o.reference - clock.to_realtime(o.local)).count()), 2);
    EXPECT_EQ(o.delay, milliseconds{10});
}

} // namespace
} // namespace chronos::ntp
