// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/message.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <vector>

namespace chronos::ptp
{
namespace
{

struct golden_vector
{
    const char* source;
    const uint8_t* bytes;
    size_t size;
    uint8_t type;
    uint8_t transport_specific;
    uint8_t version;
    uint16_t length;
    uint8_t domain;
    uint16_t flags;
    int64_t correction;
    uint64_t source_clock;
    uint16_t source_port;
    uint16_t sequence;
    uint8_t control;
    int8_t log_interval;
    uint64_t ts_seconds;
    uint32_t ts_nanoseconds;
    uint64_t port_clock;
    uint16_t port_number;
    int16_t utc_offset;
    uint8_t priority1;
    uint8_t clock_class;
    uint8_t clock_accuracy;
    uint16_t variance;
    uint8_t priority2;
    uint64_t gm_identity;
    uint16_t steps_removed;
    uint8_t time_source;
};

#include "vectors/ptp_golden_vectors.inc"

uint64_t as_u64(const clock_identity& c)
{
    uint64_t v = 0;
    for (const uint8_t b : c.bytes)
    {
        v = (v << 8) | b;
    }
    return v;
}

clock_identity cid(uint64_t v)
{
    clock_identity c;
    for (int i = 7; i >= 0; --i)
    {
        c.bytes[static_cast<size_t>(i)] = static_cast<uint8_t>(v);
        v >>= 8;
    }
    return c;
}

TEST(ptp_message, golden_vectors_from_linuxptp_decode_and_reencode_identically)
{
    ASSERT_GE(std::size(k_golden_vectors), 10U);
    for (const golden_vector& g : k_golden_vectors)
    {
        SCOPED_TRACE(g.source);
        const std::span<const uint8_t> in{g.bytes, g.size};
        message m;
        ASSERT_EQ(decode(in, m), errc::ok);
        EXPECT_EQ(static_cast<uint8_t>(m.hdr.type), g.type);
        EXPECT_EQ(m.hdr.transport_specific, g.transport_specific);
        EXPECT_EQ(m.hdr.version, g.version);
        EXPECT_EQ(m.hdr.message_length, g.length);
        EXPECT_EQ(m.hdr.domain, g.domain);
        EXPECT_EQ(m.hdr.flags, g.flags);
        EXPECT_EQ(m.hdr.correction.scaled_ns, g.correction);
        EXPECT_EQ(as_u64(m.hdr.source.clock), g.source_clock);
        EXPECT_EQ(m.hdr.source.port_number, g.source_port);
        EXPECT_EQ(m.hdr.sequence_id, g.sequence);
        EXPECT_EQ(m.hdr.control, g.control);
        EXPECT_EQ(m.hdr.log_message_interval, g.log_interval);
        EXPECT_EQ(m.timestamp.seconds, g.ts_seconds);
        EXPECT_EQ(m.timestamp.nanoseconds, g.ts_nanoseconds);
        EXPECT_EQ(as_u64(m.port.clock), g.port_clock);
        EXPECT_EQ(m.port.port_number, g.port_number);
        if (m.hdr.type == message_type::announce)
        {
            EXPECT_EQ(m.announce.current_utc_offset, g.utc_offset);
            EXPECT_EQ(m.announce.grandmaster_priority1, g.priority1);
            EXPECT_EQ(m.announce.grandmaster_quality.clock_class, g.clock_class);
            EXPECT_EQ(m.announce.grandmaster_quality.clock_accuracy, g.clock_accuracy);
            EXPECT_EQ(m.announce.grandmaster_quality.offset_scaled_log_variance, g.variance);
            EXPECT_EQ(m.announce.grandmaster_priority2, g.priority2);
            EXPECT_EQ(as_u64(m.announce.grandmaster_identity), g.gm_identity);
            EXPECT_EQ(m.announce.steps_removed, g.steps_removed);
            EXPECT_EQ(m.announce.time_source, g.time_source);
        }
        EXPECT_TRUE(m.tlvs.empty());

        std::array<uint8_t, 128> out{};
        const auto n = encode(m, out);
        ASSERT_TRUE(n.has_value());
        ASSERT_EQ(n.value(), g.size);
        EXPECT_EQ(std::memcmp(out.data(), g.bytes, g.size), 0);
    }
}

TEST(ptp_message, linuxptp_clock_identity_is_eui64_from_mac)
{
    // [CAP]: interface MAC 96:8c:d6:d0:b7:88 -> clockIdentity 968cd6.fffe.d0b788.
    const auto c = clock_identity::from_mac({0x96, 0x8c, 0xd6, 0xd0, 0xb7, 0x88});
    EXPECT_EQ(as_u64(c), 0x968cd6fffed0b788ULL);
}

message make(message_type t)
{
    message m;
    m.hdr.type = t;
    m.hdr.domain = 24;
    m.hdr.flags = flag::two_step | flag::ptp_timescale;
    m.hdr.correction = time_interval{-0x123456789ALL};
    m.hdr.source = port_identity{cid(0x0102030405060708ULL), 0xBEEF};
    m.hdr.sequence_id = 0xFFFE;
    m.hdr.control = control_field(t);
    m.hdr.log_message_interval = -3;
    m.hdr.transport_specific = 0;
    m.timestamp = ptp_timestamp{k_max_ptp_seconds, 999'999'999U};
    if (t == message_type::delay_resp || t == message_type::pdelay_resp ||
        t == message_type::pdelay_resp_follow_up || t == message_type::signaling ||
        t == message_type::management)
    {
        m.port = port_identity{cid(0xA1A2A3A4A5A6A7A8ULL), 7};
    }
    if (t == message_type::signaling || t == message_type::management)
    {
        m.timestamp = {};
    }
    if (t == message_type::announce)
    {
        m.announce = announce_body{37, 1, clock_quality_fields{6, 0x21, 0x4E5D}, 2, cid(0x1111111111111111ULL), 3, 0x20};
    }
    if (t == message_type::management)
    {
        m.management = management_body{2, 1, 0x01};
    }
    return m;
}

TEST(ptp_message, round_trip_every_type)
{
    const message_type types[] = {message_type::sync,       message_type::delay_req,
                                  message_type::pdelay_req, message_type::pdelay_resp,
                                  message_type::follow_up,  message_type::delay_resp,
                                  message_type::pdelay_resp_follow_up, message_type::announce,
                                  message_type::signaling,  message_type::management};
    for (const auto t : types)
    {
        SCOPED_TRACE(static_cast<int>(t));
        const message in = make(t);
        std::array<uint8_t, 128> buf{};
        const auto n = encode(in, buf);
        ASSERT_TRUE(n.has_value());
        EXPECT_EQ(n.value(), fixed_length(t));
        message out;
        ASSERT_EQ(decode(std::span<const uint8_t>{buf.data(), n.value()}, out), errc::ok);
        EXPECT_EQ(out.hdr.type, t);
        EXPECT_EQ(out.hdr.domain, 24);
        EXPECT_EQ(out.hdr.flags, in.hdr.flags);
        EXPECT_EQ(out.hdr.correction, in.hdr.correction);
        EXPECT_EQ(out.hdr.source, in.hdr.source);
        EXPECT_EQ(out.hdr.sequence_id, 0xFFFE);
        EXPECT_EQ(out.hdr.log_message_interval, -3);
        EXPECT_EQ(out.hdr.minor_version, k_version_minor);
        EXPECT_EQ(out.timestamp, in.timestamp);
        EXPECT_EQ(out.port, in.port);
        EXPECT_EQ(out.announce, in.announce);
        EXPECT_EQ(out.management.action, in.management.action);
        EXPECT_EQ(out.management.boundary_hops, in.management.boundary_hops);
    }
}

TEST(ptp_message, header_layout_matches_hand_assembled_bytes)
{
    // Follow_Up, domain 5, correction 1.5 ns (0x18000), seq 0x1234, 48-bit seconds.
    message m;
    m.hdr.type = message_type::follow_up;
    m.hdr.domain = 5;
    m.hdr.correction = time_interval{0x18000};
    m.hdr.source = port_identity{cid(0x0011223344556677ULL), 0x0102};
    m.hdr.sequence_id = 0x1234;
    m.hdr.control = 2;
    m.hdr.log_message_interval = -1;
    m.timestamp = ptp_timestamp{0x0000ABCD12345678ULL, 0x3B9AC9FFU};
    const std::array<uint8_t, 44> expect{
        0x08, 0x12, 0x00, 0x2C, 0x05, 0x00, 0x00, 0x00,                         // 0..7
        0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x80, 0x00,                         // correction
        0x00, 0x00, 0x00, 0x00,                                                 // reserved
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x01, 0x02,             // source
        0x12, 0x34, 0x02, 0xFF,                                                 // seq, ctl, log
        0xAB, 0xCD, 0x12, 0x34, 0x56, 0x78, 0x3B, 0x9A, 0xC9, 0xFF};            // timestamp
    std::array<uint8_t, 64> buf{};
    const auto n = encode(m, buf);
    ASSERT_TRUE(n.has_value());
    ASSERT_EQ(n.value(), 44U);
    EXPECT_EQ(std::memcmp(buf.data(), expect.data(), expect.size()), 0);
}

std::vector<uint8_t> encoded(const message& m)
{
    std::vector<uint8_t> v(256);
    const auto n = encode(m, v);
    EXPECT_TRUE(n.has_value());
    v.resize(n.value_or(0));
    return v;
}

TEST(ptp_message, rejects_short_and_inconsistent_input)
{
    const auto good = encoded(make(message_type::delay_resp));
    message m;
    for (size_t len = 0; len < good.size(); ++len)
    {
        EXPECT_EQ(decode(std::span<const uint8_t>{good.data(), len}, m), errc::malformed) << len;
    }
    EXPECT_EQ(decode(good, m), errc::ok);

    auto bad = good;
    bad[1] = 0x11; // version 1
    EXPECT_EQ(decode(bad, m), errc::not_supported);
    bad = good;
    bad[1] = 0x32; // minor version 3 is accepted
    EXPECT_EQ(decode(bad, m), errc::ok);
    for (const int t : {4, 5, 6, 7, 0xE, 0xF})
    {
        bad = good;
        bad[0] = static_cast<uint8_t>(t);
        EXPECT_EQ(decode(bad, m), errc::malformed) << t;
    }
    bad = good;
    bad[3] = 53; // messageLength below the fixed body
    EXPECT_EQ(decode(bad, m), errc::malformed);
    bad = good;
    bad[3] = 55; // longer than the datagram
    EXPECT_EQ(decode(bad, m), errc::malformed);
    bad = good;
    bad[40] = 0x3B; // nanoseconds = 0x3B9ACA00 = 1e9
    bad[41] = 0x9A;
    bad[42] = 0xCA;
    bad[43] = 0x00;
    EXPECT_EQ(decode(bad, m), errc::malformed);
}

TEST(ptp_message, ignores_link_padding_beyond_message_length)
{
    auto v = encoded(make(message_type::sync));
    v.resize(v.size() + 16, 0xEE);
    message m;
    ASSERT_EQ(decode(v, m), errc::ok);
    EXPECT_TRUE(m.tlvs.empty());
}

TEST(ptp_message, tlv_suffix_rules)
{
    message base = make(message_type::signaling);
    const std::array<uint8_t, 12> tlvs{0x00, 0x03, 0x00, 0x02, 0xAA, 0xBB,  // org ext, 2 bytes
                                       0x80, 0x08, 0x00, 0x02, 0x00, 0x00}; // pad, 2 bytes
    base.tlvs = tlvs;
    const auto v = encoded(base);
    ASSERT_EQ(v.size(), 44U + tlvs.size());
    message m;
    ASSERT_EQ(decode(v, m), errc::ok);
    ASSERT_EQ(m.tlvs.size(), tlvs.size());
    tlv_reader r{m.tlvs};
    tlv_view t;
    ASSERT_TRUE(r.next(t));
    EXPECT_EQ(t.type, tlv_type::organization_extension);
    ASSERT_EQ(t.value.size(), 2U);
    EXPECT_EQ(t.value[0], 0xAA);
    ASSERT_TRUE(r.next(t));
    EXPECT_EQ(t.type, 0x8008);
    EXPECT_FALSE(r.next(t));
    EXPECT_EQ(r.error(), errc::ok);

    // Mutated copies live in a fixed array (GCC -O3 -Wnull-dereference cannot see through
    // std::vector copies); spans select the bytes handed to decode().
    std::array<uint8_t, 44 + 12 + 2> bad{};
    const auto reset = [&] { std::copy(v.begin(), v.end(), bad.begin()); };
    const std::span<const uint8_t> same{bad.data(), v.size()};
    // Odd TLV length (linuxptp: -EBADMSG).
    reset();
    bad[44 + 3] = 0x01;
    EXPECT_EQ(decode(same, m), errc::malformed);
    // TLV length running past messageLength.
    reset();
    bad[44 + 9] = 0x04;
    EXPECT_EQ(decode(same, m), errc::malformed);
    // Trailing bytes inside messageLength that do not form a TLV header.
    reset();
    bad[v.size()] = 0;
    bad[v.size() + 1] = 0;
    bad[3] = static_cast<uint8_t>(bad.size());
    EXPECT_EQ(decode(bad, m), errc::malformed);

    // encode() refuses an invalid suffix and an undersized buffer.
    const std::array<uint8_t, 3> junk{1, 2, 3};
    message j = make(message_type::signaling);
    j.tlvs = junk;
    std::array<uint8_t, 128> buf{};
    EXPECT_EQ(encode(j, buf).error(), errc::invalid_argument);
    std::array<uint8_t, 43> small{};
    EXPECT_EQ(encode(make(message_type::sync), small).error(), errc::no_resources);
    message badts = make(message_type::sync);
    badts.timestamp.nanoseconds = 1'000'000'000U;
    EXPECT_EQ(encode(badts, buf).error(), errc::invalid_argument);
}

TEST(ptp_message, management_and_signaling_decode_their_targets)
{
    const auto v = encoded(make(message_type::management));
    message m;
    ASSERT_EQ(decode(v, m), errc::ok);
    EXPECT_EQ(m.port.port_number, 7);
    EXPECT_EQ(m.management.starting_boundary_hops, 2);
    EXPECT_EQ(m.management.action, 1);
}

TEST(ptp_types, timestamp_and_interval_conversions)
{
    EXPECT_EQ(ptp_timestamp(1, 5).to_ns().value(), nanoseconds{1'000'000'005});
    EXPECT_EQ(ptp_timestamp(k_max_ptp_seconds, 0).to_ns().error(), errc::out_of_range);
    EXPECT_EQ(ptp_timestamp(0, 1'000'000'000U).to_ns().error(), errc::out_of_range);
    EXPECT_EQ(ptp_timestamp::from_ns(nanoseconds{-1}).error(), errc::out_of_range);
    const auto t = ptp_timestamp::from_ns(nanoseconds{1'700'000'000'123'456'789LL});
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(t.value().seconds, 1'700'000'000U);
    EXPECT_EQ(t.value().nanoseconds, 123'456'789U);

    EXPECT_EQ(time_interval{0x18000}.to_ns(), nanoseconds{2});   // 1.5 -> 2
    EXPECT_EQ(time_interval{0x17FFF}.to_ns(), nanoseconds{1});
    EXPECT_EQ(time_interval{-0x18000}.to_ns(), nanoseconds{-2});
    EXPECT_EQ(time_interval{-0x17FFF}.to_ns(), nanoseconds{-1});
    EXPECT_EQ(time_interval::from_ns(nanoseconds{-3}).scaled_ns, -3 * 65536);
    EXPECT_EQ(time_interval::from_ns(nanoseconds::max()).scaled_ns, time_interval::k_too_big);
}

TEST(ptp_types, accuracy_table_from_wireshark_descriptions)
{
    EXPECT_EQ(accuracy_bound(0x20).value(), nanoseconds{25});
    EXPECT_EQ(accuracy_bound(0x21).value(), nanoseconds{100});
    EXPECT_EQ(accuracy_bound(0x23).value(), nanoseconds{1'000});
    EXPECT_EQ(accuracy_bound(0x29).value(), nanoseconds{1'000'000});
    EXPECT_EQ(accuracy_bound(0x2F).value(), nanoseconds{1'000'000'000});
    EXPECT_EQ(accuracy_bound(0x30).value(), nanoseconds{10'000'000'000});
    EXPECT_EQ(accuracy_bound(0x31).error(), errc::not_found);
    EXPECT_EQ(accuracy_bound(0xFE).error(), errc::not_found);
    EXPECT_EQ(accuracy_for_bound(nanoseconds{90}), 0x21);
    EXPECT_EQ(accuracy_for_bound(nanoseconds{100}), 0x21);
    EXPECT_EQ(accuracy_for_bound(nanoseconds{101}), 0x22);
    EXPECT_EQ(accuracy_for_bound(nanoseconds::max()), k_clock_accuracy_unknown);
}

TEST(ptp_sequence, serial_distance_and_staleness_across_wrap)
{
    EXPECT_EQ(sequence::distance(0xFFFF, 0x0000), 1);
    EXPECT_EQ(sequence::distance(0x0000, 0xFFFF), -1);
    EXPECT_EQ(sequence::distance(10, 10), 0);
    EXPECT_EQ(sequence::distance(0, 0x8000), -32768);
    EXPECT_TRUE(sequence::is_stale(0x0001, 0xFFFF, 128));  // two behind across wrap
    EXPECT_TRUE(sequence::is_stale(5, 5, 128));            // duplicate
    EXPECT_FALSE(sequence::is_stale(0xFFFF, 0x0000, 128)); // next across wrap
    EXPECT_FALSE(sequence::is_stale(1000, 0, 128));        // restart
}

} // namespace
} // namespace chronos::ptp
