// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// In-process NTS interop against a local simulated peer (RFC 8915 §5 fields only).
// Shared toy AEAD stands in for keys that NTS-KE/TLS would export; KE remains out of tree.

#include "chronos/ntp/nts.hpp"

#include "ntp_test_support.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <deque>
#include <vector>

namespace chronos::ntp
{
namespace
{

using namespace test;

constexpr size_t pad4(size_t n) noexcept
{
    return (n + 3U) & ~size_t{3U};
}

class toy_aead final : public nts_aead
{
public:
    [[nodiscard]] size_t nonce_size() const noexcept override
    {
        return 16;
    }
    [[nodiscard]] size_t max_nonce_size() const noexcept override
    {
        return 16;
    }
    [[nodiscard]] size_t overhead() const noexcept override
    {
        return 16;
    }

    [[nodiscard]] errc seal(std::span<const uint8_t> nonce, std::span<const uint8_t> associated_data,
                            std::span<const uint8_t> plaintext, std::span<uint8_t> out) noexcept override
    {
        if (out.size() != plaintext.size() + overhead())
        {
            return errc::invalid_argument;
        }
        tag(nonce, associated_data, plaintext, out.first(overhead()));
        for (size_t i = 0; i < plaintext.size(); ++i)
        {
            out[overhead() + i] = static_cast<uint8_t>(plaintext[i] ^ keystream(nonce, i));
        }
        return errc::ok;
    }

    [[nodiscard]] errc open(std::span<const uint8_t> nonce, std::span<const uint8_t> associated_data,
                            std::span<const uint8_t> ciphertext, std::span<uint8_t> out) noexcept override
    {
        if (ciphertext.size() < overhead() || out.size() < ciphertext.size() - overhead())
        {
            return errc::rejected;
        }
        const size_t pt_len = ciphertext.size() - overhead();
        std::array<uint8_t, 1024> plain{};
        if (pt_len > plain.size())
        {
            return errc::rejected;
        }
        for (size_t i = 0; i < pt_len; ++i)
        {
            plain[i] = static_cast<uint8_t>(ciphertext[overhead() + i] ^ keystream(nonce, i));
        }
        std::array<uint8_t, 16> expect{};
        tag(nonce, associated_data, std::span<const uint8_t>{plain.data(), pt_len}, expect);
        if (!constant_time_equal(expect, ciphertext.first(overhead())))
        {
            return errc::rejected;
        }
        std::memcpy(out.data(), plain.data(), pt_len);
        return errc::ok;
    }

private:
    static uint8_t keystream(std::span<const uint8_t> nonce, size_t i) noexcept
    {
        uint8_t x = static_cast<uint8_t>(i);
        for (const uint8_t b : nonce)
        {
            x = static_cast<uint8_t>(x ^ b);
        }
        return x;
    }

    static void tag(std::span<const uint8_t> nonce, std::span<const uint8_t> ad,
                    std::span<const uint8_t> pt, std::span<uint8_t> out) noexcept
    {
        uint64_t h = 1469598103934665603ULL;
        auto mix = [&](std::span<const uint8_t> s)
        {
            for (const uint8_t b : s)
            {
                h = (h ^ b) * 1099511628211ULL;
            }
        };
        mix(nonce);
        mix(ad);
        mix(pt);
        for (size_t i = 0; i < out.size(); ++i)
        {
            h = (h ^ i) * 1099511628211ULL;
            out[i] = static_cast<uint8_t>(h >> 32U);
        }
    }
};

class toy_cookies final : public nts_cookie_store
{
public:
    [[nodiscard]] size_t count() const noexcept override
    {
        return jar.size();
    }

    [[nodiscard]] result<size_t> take(std::span<uint8_t> out) noexcept override
    {
        if (jar.empty())
        {
            return errc::not_found;
        }
        const auto& c = jar.front();
        if (out.size() < c.size())
        {
            return errc::no_resources;
        }
        std::memcpy(out.data(), c.data(), c.size());
        const size_t n = c.size();
        jar.pop_front();
        return n;
    }

    [[nodiscard]] errc put(std::span<const uint8_t> cookie) noexcept override
    {
        if (jar.size() >= capacity)
        {
            return errc::no_resources;
        }
        jar.emplace_back(cookie.begin(), cookie.end());
        return errc::ok;
    }

    void seed(std::span<const uint8_t> cookie)
    {
        jar.emplace_back(cookie.begin(), cookie.end());
    }

    size_t capacity{8};
    std::deque<std::vector<uint8_t>> jar;
};

std::vector<uint8_t> client_header()
{
    header h;
    h.mode = mode::client;
    h.version = 4;
    std::vector<uint8_t> v(k_header_size);
    EXPECT_EQ(encode_header(h, v), errc::ok);
    return v;
}

std::vector<uint8_t> server_header_echoing(std::span<const uint8_t> request)
{
    const result<header> req = decode_header(request);
    header h;
    h.mode = mode::server;
    h.version = 4;
    h.stratum = 1;
    h.origin = req.value().transmit;
    h.receive = req.value().transmit;
    h.transmit = req.value().transmit;
    std::vector<uint8_t> v(k_header_size);
    EXPECT_EQ(encode_header(h, v), errc::ok);
    return v;
}

/// Local simulated NTS peer: opens the client's authenticator AD, echoes UID, refills cookies.
class simulated_nts_peer
{
public:
    explicit simulated_nts_peer(nts_aead& aead) noexcept
        : m_aead(aead)
    {
    }

    [[nodiscard]] errc respond(std::span<const uint8_t> request, std::span<const uint8_t> nonce,
                               std::span<const std::vector<uint8_t>> cookies_out,
                               std::vector<uint8_t>& out) noexcept
    {
        const result<packet_view> view = parse_packet(request);
        if (!view)
        {
            return view.error();
        }

        extension_field uid{};
        extension_field auth{};
        extension_reader r(view.value().extensions, k_header_size);
        extension_field f{};
        while (r.next(f) == errc::ok)
        {
            if (f.type == field_type::unique_identifier)
            {
                uid = f;
            }
            if (f.type == field_type::nts_authenticator)
            {
                auth = f;
            }
        }
        if (uid.body.size() != k_nts_unique_id_size || auth.body.size() < 4U)
        {
            return errc::malformed;
        }

        // Authenticator body: nonce_len | ciphertext_len | nonce | ciphertext (RFC 8915 §5.6).
        const uint16_t nonce_len = load_be16(auth.body.data());
        const uint16_t ct_len = load_be16(auth.body.data() + 2);
        const size_t n_padded = pad4(nonce_len);
        if (auth.body.size() < 4U + n_padded + ct_len)
        {
            return errc::malformed;
        }
        const std::span<const uint8_t> req_nonce{auth.body.data() + 4, nonce_len};
        const std::span<const uint8_t> ct{auth.body.data() + 4 + n_padded, ct_len};
        std::array<uint8_t, 512> plain{};
        // AD is the NTP header through the last extension before the authenticator.
        const size_t ad_len = static_cast<size_t>(auth.body.data() - request.data()) - 4U;
        if (m_aead.open(req_nonce, std::span<const uint8_t>{request.data(), ad_len}, ct, plain) !=
            errc::ok)
        {
            return errc::rejected;
        }

        out = server_header_echoing(request);
        size_t length = out.size();
        out.resize(2048);
        if (append_extension(std::span<uint8_t>{out}, length, field_type::unique_identifier,
                             uid.body) != errc::ok)
        {
            return errc::no_resources;
        }

        std::vector<uint8_t> inner;
        for (const auto& c : cookies_out)
        {
            const size_t at = inner.size();
            const size_t total = pad4(4U + c.size()) < k_min_extension_size ? k_min_extension_size
                                                                           : pad4(4U + c.size());
            inner.resize(at + total, 0);
            store_be16(inner.data() + at, field_type::nts_cookie);
            store_be16(inner.data() + at + 2, static_cast<uint16_t>(total));
            std::memcpy(inner.data() + at + 4, c.data(), c.size());
        }

        const size_t out_nonce_len = m_aead.nonce_size();
        const size_t out_ct_len = inner.size() + m_aead.overhead();
        const size_t out_n_padded = pad4(out_nonce_len);
        size_t auth_total = 4U + 4U + out_n_padded + pad4(out_ct_len);
        if (auth_total < k_min_last_extension_size)
        {
            auth_total = k_min_last_extension_size;
        }
        if (length + auth_total > out.size())
        {
            out.resize(length + auth_total);
        }
        uint8_t* af = out.data() + length;
        std::memset(af, 0, auth_total);
        store_be16(af, field_type::nts_authenticator);
        store_be16(af + 2, static_cast<uint16_t>(auth_total));
        store_be16(af + 4, static_cast<uint16_t>(out_nonce_len));
        store_be16(af + 6, static_cast<uint16_t>(out_ct_len));
        std::memcpy(af + 8, nonce.data(), out_nonce_len);
        std::vector<uint8_t> out_ct(out_ct_len);
        if (m_aead.seal(nonce, std::span<const uint8_t>{out.data(), length}, inner, out_ct) !=
            errc::ok)
        {
            return errc::rejected;
        }
        std::memcpy(af + 8 + out_n_padded, out_ct.data(), out_ct_len);
        length += auth_total;
        out.resize(length);
        return errc::ok;
    }

private:
    nts_aead& m_aead;
};

TEST(nts_sim_peer, two_round_trips_refill_cookies)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng{0xA11CEULL};
    nts_client client{{&aead, &cookies}};
    simulated_nts_peer peer{aead};

    const uint8_t seed[] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80};
    cookies.seed(seed);

    for (int round = 0; round < 2; ++round)
    {
        std::vector<uint8_t> req = client_header();
        req.resize(1500);
        size_t length = k_header_size;
        ASSERT_EQ(client.append_request(req, length, rng), errc::ok) << "round " << round;
        req.resize(length);

        const std::vector<uint8_t> refill = {static_cast<uint8_t>(0xA0 + round), 0x01, 0x02, 0x03,
                                             0x04, 0x05, 0x06, 0x07};
        const std::vector<uint8_t> cookies_out[] = {refill};
        std::array<uint8_t, 16> nonce{};
        nonce.fill(static_cast<uint8_t>(0x30 + round));

        std::vector<uint8_t> resp;
        ASSERT_EQ(peer.respond(req, nonce, cookies_out, resp), errc::ok) << "round " << round;

        std::array<uint8_t, 512> scratch{};
        const result<packet_view> view = parse_packet(resp);
        ASSERT_TRUE(view);
        ASSERT_EQ(client.verify_response(view.value(), scratch), errc::ok) << "round " << round;
        EXPECT_GE(cookies.count(), 1U);
    }
}

TEST(nts_sim_peer, rejects_tampered_authenticator)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng{0xBEEFULL};
    nts_client client{{&aead, &cookies}};
    simulated_nts_peer peer{aead};

    const uint8_t seed[] = {1, 2, 3, 4, 5, 6, 7, 8};
    cookies.seed(seed);

    std::vector<uint8_t> req = client_header();
    req.resize(1500);
    size_t length = k_header_size;
    ASSERT_EQ(client.append_request(req, length, rng), errc::ok);
    req.resize(length);

    // Flip a byte in the authenticator ciphertext region.
    ASSERT_GT(req.size(), k_header_size + 8U);
    req.back() = static_cast<uint8_t>(req.back() ^ 0xFFU);

    const std::vector<uint8_t> refill = {9, 9, 9, 9, 9, 9, 9, 9};
    const std::vector<uint8_t> cookies_out[] = {refill};
    std::array<uint8_t, 16> nonce{};
    std::vector<uint8_t> resp;
    EXPECT_EQ(peer.respond(req, nonce, cookies_out, resp), errc::rejected);
}

} // namespace
} // namespace chronos::ntp
