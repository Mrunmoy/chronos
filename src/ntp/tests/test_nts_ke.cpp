// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// NTS-KE over an injected secure stream (no TLS library). Distinct from the NTP sim-peer toy
// AEAD: the installer below only records key material; it does not construct toy_aead.

#include "chronos/ntp/nts_ke.hpp"

#include <gtest/gtest.h>

#include <cstring>
#include <deque>
#include <vector>

namespace chronos::ntp
{
namespace
{

void wr16(uint8_t* p, uint16_t v)
{
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    p[1] = static_cast<uint8_t>(v & 0xFFU);
}

class loopback_stream final : public secure_stream
{
public:
    std::deque<uint8_t> server_to_client;
    std::vector<uint8_t> client_writes;

    errc write_all(std::span<const uint8_t> data) noexcept override
    {
        client_writes.insert(client_writes.end(), data.begin(), data.end());
        return errc::ok;
    }

    errc read_exact(std::span<uint8_t> out) noexcept override
    {
        if (server_to_client.size() < out.size())
        {
            return errc::unavailable;
        }
        for (uint8_t& b : out)
        {
            b = server_to_client.front();
            server_to_client.pop_front();
        }
        return errc::ok;
    }

    void push_record(bool critical, uint16_t type, std::span<const uint8_t> body)
    {
        const uint16_t tf = static_cast<uint16_t>((critical ? 0x8000U : 0U) | (type & 0x7FFFU));
        uint8_t hdr[4];
        wr16(hdr, tf);
        wr16(hdr + 2, static_cast<uint16_t>(body.size()));
        server_to_client.insert(server_to_client.end(), hdr, hdr + 4);
        server_to_client.insert(server_to_client.end(), body.begin(), body.end());
    }
};

class recording_exporter final : public nts_exporter
{
public:
    std::vector<uint8_t> last_context;
    errc export_keys(std::span<const uint8_t> context, std::span<uint8_t> out) noexcept override
    {
        last_context.assign(context.begin(), context.end());
        for (size_t i = 0; i < out.size(); ++i)
        {
            out[i] = static_cast<uint8_t>(0xA0 + i);
        }
        return errc::ok;
    }
};

class recording_installer final : public nts_aead_installer
{
public:
    uint16_t aead_id{0};
    std::vector<uint8_t> c2s;
    std::vector<uint8_t> s2c;
    errc install(uint16_t id, std::span<const uint8_t> c2s_key,
                 std::span<const uint8_t> s2c_key) noexcept override
    {
        aead_id = id;
        c2s.assign(c2s_key.begin(), c2s_key.end());
        s2c.assign(s2c_key.begin(), s2c_key.end());
        return errc::ok;
    }
};

class memory_cookies final : public nts_cookie_store
{
public:
    std::vector<std::vector<uint8_t>> items;
    [[nodiscard]] size_t count() const noexcept override
    {
        return items.size();
    }
    result<size_t> take(std::span<uint8_t> out) noexcept override
    {
        if (items.empty())
        {
            return errc::not_found;
        }
        const auto& c = items.front();
        if (out.size() < c.size())
        {
            return errc::no_resources;
        }
        std::memcpy(out.data(), c.data(), c.size());
        const size_t n = c.size();
        items.erase(items.begin());
        return n;
    }
    errc put(std::span<const uint8_t> cookie) noexcept override
    {
        items.emplace_back(cookie.begin(), cookie.end());
        return errc::ok;
    }
};

TEST(nts_ke, append_and_parse_round_trip)
{
    std::array<uint8_t, 64> buf{};
    size_t len = 0;
    const uint8_t body[] = {0x00, 0x0F};
    ASSERT_EQ(nts_ke_append_record(buf, len, true, k_nts_ke_aead_algo, body), errc::ok);
    size_t off = 0;
    const auto rec = nts_ke_parse_record(std::span<const uint8_t>{buf.data(), len}, off);
    ASSERT_TRUE(rec);
    EXPECT_TRUE(rec.value().critical);
    EXPECT_EQ(rec.value().type, k_nts_ke_aead_algo);
    EXPECT_EQ(rec.value().body.size(), 2U);
    EXPECT_EQ(off, len);
}

TEST(nts_ke, client_run_over_injected_secure_stream_installs_keys_and_cookies)
{
    loopback_stream stream;
    // Server response: Next Protocol NTPv4, AEAD 15, two cookies, port, EOM.
    uint8_t proto[] = {0x00, 0x00};
    stream.push_record(true, k_nts_ke_next_protocol, proto);
    uint8_t aead[] = {0x00, 0x0F};
    stream.push_record(true, k_nts_ke_aead_algo, aead);
    uint8_t cookie1[] = {0xC1, 0xC2, 0xC3, 0xC4};
    uint8_t cookie2[] = {0xD1, 0xD2, 0xD3, 0xD4, 0xD5};
    stream.push_record(false, k_nts_ke_new_cookie_ntp, cookie1);
    stream.push_record(false, k_nts_ke_new_cookie_ntp, cookie2);
    uint8_t port[] = {0x01, 0xBB}; // 443
    stream.push_record(false, k_nts_ke_ntp_port, port);
    stream.push_record(true, k_nts_ke_end_of_message, {});

    recording_exporter exporter;
    recording_installer installer;
    memory_cookies cookies;
    nts_ke_result result{};
    ASSERT_EQ(nts_ke_client_run(stream, exporter, installer, cookies, result), errc::ok);

    EXPECT_EQ(result.next_protocol, k_nts_proto_ntpv4);
    EXPECT_EQ(result.aead_id, k_nts_aead_aes_siv_cmac_256);
    EXPECT_EQ(result.ntp_port, 443);
    EXPECT_EQ(result.cookies, 2U);
    EXPECT_EQ(cookies.count(), 2U);
    EXPECT_EQ(installer.aead_id, k_nts_aead_aes_siv_cmac_256);
    EXPECT_EQ(installer.c2s.size(), 32U);
    EXPECT_EQ(installer.s2c.size(), 32U);
    EXPECT_NE(installer.c2s, installer.s2c);
    // Exporter context = next_protocol || aead_id
    ASSERT_EQ(exporter.last_context.size(), 4U);
    EXPECT_EQ(exporter.last_context[0], 0x00);
    EXPECT_EQ(exporter.last_context[1], 0x00);
    EXPECT_EQ(exporter.last_context[2], 0x00);
    EXPECT_EQ(exporter.last_context[3], 0x0F);
    // Client must have written critical Next Protocol + AEAD + EOM.
    EXPECT_GE(stream.client_writes.size(), 4U + 2U + 4U + 2U + 4U);
}

TEST(nts_ke, client_rejects_missing_cookie_or_error_record)
{
    loopback_stream stream;
    uint8_t proto[] = {0x00, 0x00};
    stream.push_record(true, k_nts_ke_next_protocol, proto);
    uint8_t aead[] = {0x00, 0x0F};
    stream.push_record(true, k_nts_ke_aead_algo, aead);
    stream.push_record(true, k_nts_ke_end_of_message, {}); // no cookies

    recording_exporter exporter;
    recording_installer installer;
    memory_cookies cookies;
    nts_ke_result result{};
    EXPECT_EQ(nts_ke_client_run(stream, exporter, installer, cookies, result), errc::rejected);

    loopback_stream stream2;
    uint8_t err_body[] = {0x00, 0x01};
    stream2.push_record(true, k_nts_ke_error, err_body);
    EXPECT_EQ(nts_ke_client_run(stream2, exporter, installer, cookies, result), errc::rejected);
}

} // namespace
} // namespace chronos::ntp
