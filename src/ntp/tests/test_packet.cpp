// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/packet.hpp"

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace chronos::ntp
{
namespace
{

std::vector<uint8_t> header_bytes()
{
    header h;
    h.mode = mode::server;
    h.stratum = 1;
    std::vector<uint8_t> v(k_header_size);
    EXPECT_EQ(encode_header(h, v), errc::ok);
    return v;
}

void add_field(std::vector<uint8_t>& v, uint16_t type, size_t total)
{
    const size_t at = v.size();
    v.resize(at + total, 0);
    store_be16(v.data() + at, type);
    store_be16(v.data() + at + 2, static_cast<uint16_t>(total));
}

TEST(ntp_packet, header_layout_matches_rfc5905_figure8)
{
    header h;
    h.leap = leap_indicator::insert;
    h.version = 4;
    h.mode = mode::client;
    h.stratum = 2;
    h.poll = 6;
    h.precision = -20;
    h.root_delay.raw = 0x00010002;
    h.root_dispersion.raw = 0x00030004;
    h.reference_id = ascii_id("GPS\0");
    h.reference.raw = 0x0102030405060708ULL;
    h.origin.raw = 0x1112131415161718ULL;
    h.receive.raw = 0x2122232425262728ULL;
    h.transmit.raw = 0x3132333435363738ULL;
    std::array<uint8_t, k_header_size> b{};
    ASSERT_EQ(encode_header(h, b), errc::ok);
    EXPECT_EQ(b[0], 0x63); // LI=1, VN=4, mode=3
    EXPECT_EQ(b[1], 2);
    EXPECT_EQ(b[2], 6);
    EXPECT_EQ(b[3], 0xEC);
    EXPECT_EQ(b[4], 0x00);
    EXPECT_EQ(b[7], 0x02);
    EXPECT_EQ(b[12], 'G');
    EXPECT_EQ(b[15], 0);
    EXPECT_EQ(b[16], 0x01);
    EXPECT_EQ(b[47], 0x38);
    const result<header> d = decode_header(b);
    ASSERT_TRUE(d);
    EXPECT_EQ(d.value(), h);
}

TEST(ntp_packet, data_minimised_request_first_octet_is_0x23)
{
    header h;
    std::array<uint8_t, k_header_size> b{};
    ASSERT_EQ(encode_header(h, b), errc::ok);
    EXPECT_EQ(b[0], 0x23);
}

TEST(ntp_packet, rejects_short_and_misaligned_input)
{
    std::vector<uint8_t> v = header_bytes();
    EXPECT_EQ(parse_packet(std::span<const uint8_t>{v.data(), 47}).error(), errc::malformed);
    v.push_back(0);
    EXPECT_EQ(parse_packet(v).error(), errc::malformed);
    std::array<uint8_t, 10> small{};
    EXPECT_EQ(encode_header(header{}, small), errc::no_resources);
}

TEST(ntp_packet, plain_header_parses)
{
    const std::vector<uint8_t> v = header_bytes();
    const result<packet_view> p = parse_packet(v);
    ASSERT_TRUE(p);
    EXPECT_FALSE(p.value().mac.present);
    EXPECT_EQ(p.value().extension_count, 0);
    EXPECT_TRUE(p.value().extensions.empty());
}

TEST(ntp_packet, mac_trailers_and_crypto_nak)
{
    for (const size_t digest : {16U, 20U})
    {
        std::vector<uint8_t> v = header_bytes();
        v.resize(v.size() + 4 + digest, 0xAB);
        store_be32(v.data() + k_header_size, 42);
        const result<packet_view> p = parse_packet(v);
        ASSERT_TRUE(p);
        EXPECT_TRUE(p.value().mac.present);
        EXPECT_EQ(p.value().mac.key_id, 42U);
        EXPECT_EQ(p.value().mac.digest.size(), digest);
        EXPECT_EQ(p.value().mac.offset, k_header_size);
        EXPECT_FALSE(p.value().mac.is_crypto_nak());
    }
    std::vector<uint8_t> nak = header_bytes();
    nak.resize(nak.size() + 4, 0);
    const result<packet_view> p = parse_packet(nak);
    ASSERT_TRUE(p);
    EXPECT_TRUE(p.value().mac.is_crypto_nak());
}

TEST(ntp_packet, trailers_that_are_neither_mac_nor_field_are_malformed)
{
    for (const size_t extra : {8U, 12U, 16U})
    {
        std::vector<uint8_t> v = header_bytes();
        v.resize(v.size() + extra, 0);
        EXPECT_EQ(parse_packet(v).error(), errc::malformed) << extra;
    }
}

TEST(ntp_packet, extension_fields_without_mac_follow_rfc7822)
{
    std::vector<uint8_t> one = header_bytes();
    add_field(one, field_type::unique_identifier, 36);
    result<packet_view> p = parse_packet(one);
    ASSERT_TRUE(p);
    EXPECT_EQ(p.value().extension_count, 1);

    std::vector<uint8_t> two = header_bytes();
    add_field(two, 0x2005, 16);
    add_field(two, field_type::unique_identifier, 28);
    p = parse_packet(two);
    ASSERT_TRUE(p);
    EXPECT_EQ(p.value().extension_count, 2);
    extension_reader r(p.value().extensions, k_header_size);
    extension_field f;
    ASSERT_EQ(r.next(f), errc::ok);
    EXPECT_EQ(f.type, 0x2005);
    EXPECT_EQ(f.offset, k_header_size);
    EXPECT_EQ(f.body.size(), 12U);
    ASSERT_EQ(r.next(f), errc::ok);
    EXPECT_EQ(f.type, field_type::unique_identifier);
    EXPECT_EQ(f.offset, k_header_size + 16);
    EXPECT_EQ(r.next(f), errc::not_found);

    // A last field shorter than 28 octets in a MAC-less packet is malformed.
    std::vector<uint8_t> short_last = header_bytes();
    add_field(short_last, 0x2005, 28);
    add_field(short_last, 0x2005, 16);
    short_last.resize(short_last.size()); // 16-octet tail looks like neither MAC nor field
    EXPECT_EQ(parse_packet(short_last).error(), errc::malformed);
}

TEST(ntp_packet, extension_field_then_mac)
{
    std::vector<uint8_t> v = header_bytes();
    add_field(v, 0x0200, 16);
    v.resize(v.size() + 20, 0x11);
    store_be32(v.data() + k_header_size + 16, 5);
    const result<packet_view> p = parse_packet(v);
    ASSERT_TRUE(p);
    EXPECT_EQ(p.value().extension_count, 1);
    EXPECT_TRUE(p.value().mac.present);
    EXPECT_EQ(p.value().mac.offset, k_header_size + 16);
    EXPECT_EQ(p.value().extensions.size(), 16U);
}

TEST(ntp_packet, rejects_bad_field_lengths)
{
    for (const uint16_t len : {uint16_t{0}, uint16_t{12}, uint16_t{30}, uint16_t{200}})
    {
        std::vector<uint8_t> v = header_bytes();
        v.resize(v.size() + 40, 0);
        store_be16(v.data() + k_header_size, 0x0104);
        store_be16(v.data() + k_header_size + 2, len);
        EXPECT_EQ(parse_packet(v).error(), errc::malformed) << len;
    }
}

TEST(ntp_packet, enforces_limits)
{
    std::vector<uint8_t> v = header_bytes();
    for (int i = 0; i < 5; ++i)
    {
        add_field(v, 0x0104, 28);
    }
    parse_limits lim;
    lim.max_extension_fields = 4;
    EXPECT_EQ(parse_packet(v, lim).error(), errc::rejected);
    lim.max_extension_fields = 5;
    EXPECT_TRUE(parse_packet(v, lim));
    lim.max_packet_size = 64;
    EXPECT_EQ(parse_packet(v, lim).error(), errc::rejected);
}

TEST(ntp_packet, append_extension_pads_and_bounds)
{
    std::array<uint8_t, 56> buf{};
    buf.fill(0xFF);
    size_t len = 0;
    const std::array<uint8_t, 5> body{1, 2, 3, 4, 5};
    ASSERT_EQ(append_extension(buf, len, 0x0104, body), errc::ok);
    EXPECT_EQ(len, 16U); // 4 + 5 -> 12, raised to the 16-octet minimum
    EXPECT_EQ(load_be16(buf.data() + 2), 16);
    EXPECT_EQ(buf[8], 5);
    EXPECT_EQ(buf[9], 0);
    EXPECT_EQ(buf[15], 0);
    ASSERT_EQ(append_extension(buf, len, 0x0104, body, k_min_last_extension_size), errc::ok);
    EXPECT_EQ(len, 44U);
    EXPECT_EQ(append_extension(buf, len, 0x0104, body), errc::no_resources);
    EXPECT_EQ(len, 44U);
}

TEST(ntp_packet, relaxed_reader_accepts_short_inner_fields)
{
    std::array<uint8_t, 12> inner{};
    store_be16(inner.data(), 0x0204);
    store_be16(inner.data() + 2, 8);
    store_be16(inner.data() + 8, 0x0204);
    store_be16(inner.data() + 10, 4);
    extension_reader r(inner, 0, true);
    extension_field f;
    ASSERT_EQ(r.next(f), errc::ok);
    EXPECT_EQ(f.body.size(), 4U);
    ASSERT_EQ(r.next(f), errc::ok);
    EXPECT_TRUE(f.body.empty());
    EXPECT_EQ(r.next(f), errc::not_found);

    extension_reader strict(inner, 0, false);
    EXPECT_EQ(strict.next(f), errc::malformed);
    EXPECT_EQ(strict.next(f), errc::malformed); // stays failed
}

TEST(ntp_packet, kiss_codes)
{
    EXPECT_EQ(kiss::rate, 0x52415445U);
    EXPECT_EQ(kiss::deny, 0x44454E59U);
    header h;
    h.stratum = 0;
    EXPECT_TRUE(h.is_kiss_of_death());
}

} // namespace
} // namespace chronos::ntp
