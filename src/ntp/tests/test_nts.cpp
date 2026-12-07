// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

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

/// @brief Deterministic test AEAD (NOT cryptographic): FNV tag + XOR "cipher".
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

    [[nodiscard]] errc seal(std::span<const uint8_t> nonce,
                            std::span<const uint8_t> associated_data,
                            std::span<const uint8_t> plaintext,
                            std::span<uint8_t> out) noexcept override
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

    [[nodiscard]] errc open(std::span<const uint8_t> nonce,
                            std::span<const uint8_t> associated_data,
                            std::span<const uint8_t> ciphertext,
                            std::span<uint8_t> out) noexcept override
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

/// Build an NTS response that authenticates @p ad_prefix and carries encrypted cookie bodies.
std::vector<uint8_t> make_nts_response(std::span<const uint8_t> ad_prefix,
                                       std::span<const uint8_t> uid,
                                       std::span<const std::vector<uint8_t>> cookies,
                                       toy_aead& aead, std::span<const uint8_t> nonce)
{
    std::vector<uint8_t> pkt(ad_prefix.begin(), ad_prefix.end());
    size_t length = pkt.size();
    pkt.resize(2048);
    EXPECT_EQ(append_extension(std::span<uint8_t>{pkt}, length, field_type::unique_identifier, uid),
              errc::ok);

    // Encrypted inner: one or more cookie fields (relaxed length rules on open).
    std::vector<uint8_t> inner;
    for (const auto& c : cookies)
    {
        const size_t at = inner.size();
        const size_t total =
            pad4(4U + c.size()) < k_min_extension_size ? k_min_extension_size : pad4(4U + c.size());
        inner.resize(at + total, 0);
        store_be16(inner.data() + at, field_type::nts_cookie);
        store_be16(inner.data() + at + 2, static_cast<uint16_t>(total));
        std::memcpy(inner.data() + at + 4, c.data(), c.size());
    }

    const size_t nonce_len = aead.nonce_size();
    const size_t ct_len = inner.size() + aead.overhead();
    const size_t n_padded = pad4(nonce_len);
    size_t auth_total = 4U + 4U + n_padded + pad4(ct_len);
    if (auth_total < k_min_last_extension_size)
    {
        auth_total = k_min_last_extension_size;
    }
    if (length + auth_total > pkt.size())
    {
        pkt.resize(length + auth_total);
    }
    uint8_t* f = pkt.data() + length;
    std::memset(f, 0, auth_total);
    store_be16(f, field_type::nts_authenticator);
    store_be16(f + 2, static_cast<uint16_t>(auth_total));
    store_be16(f + 4, static_cast<uint16_t>(nonce_len));
    store_be16(f + 6, static_cast<uint16_t>(ct_len));
    std::memcpy(f + 8, nonce.data(), nonce_len);
    std::vector<uint8_t> ct(ct_len);
    EXPECT_EQ(aead.seal(nonce, std::span<const uint8_t>{pkt.data(), length}, inner, ct), errc::ok);
    std::memcpy(f + 8 + n_padded, ct.data(), ct_len);
    length += auth_total;
    pkt.resize(length);
    return pkt;
}

TEST(nts_client, append_request_requires_cookie_and_marks_pending)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng;
    nts_client client{{&aead, &cookies}};

    std::vector<uint8_t> buf = client_header();
    buf.resize(1500);
    size_t length = k_header_size;
    EXPECT_EQ(client.append_request(buf, length, rng), errc::not_found);

    const uint8_t seed_cookie[] = {1, 2, 3, 4, 5, 6, 7, 8};
    cookies.seed(seed_cookie);
    length = k_header_size;
    ASSERT_EQ(client.append_request(buf, length, rng), errc::ok);
    EXPECT_GT(length, k_header_size);
    EXPECT_EQ(cookies.count(), 0U);

    buf.resize(length);
    const result<packet_view> view = parse_packet(buf);
    ASSERT_TRUE(view);
    EXPECT_FALSE(view.value().mac.present);
    EXPECT_GE(view.value().extension_count, 3U); // UID, cookie, authenticator (+ placeholders)

    extension_reader r(view.value().extensions, k_header_size);
    extension_field f;
    ASSERT_EQ(r.next(f), errc::ok);
    EXPECT_EQ(f.type, field_type::unique_identifier);
    EXPECT_EQ(f.body.size(), k_nts_unique_id_size);
}

TEST(nts_client, verify_response_accepts_matching_uid_and_refills_cookies)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng{0xC0FFEEULL};
    nts_client client{{&aead, &cookies}};

    const uint8_t seed_cookie[] = {9, 9, 9, 9, 1, 2, 3, 4};
    cookies.seed(seed_cookie);

    std::vector<uint8_t> req = client_header();
    req.resize(1500);
    size_t length = k_header_size;
    ASSERT_EQ(client.append_request(req, length, rng), errc::ok);
    req.resize(length);

    // Pull the unique id from the request.
    const result<packet_view> req_view = parse_packet(req);
    ASSERT_TRUE(req_view);
    extension_reader rr(req_view.value().extensions, k_header_size);
    extension_field uid_field;
    ASSERT_EQ(rr.next(uid_field), errc::ok);
    ASSERT_EQ(uid_field.type, field_type::unique_identifier);

    std::vector<uint8_t> resp_prefix = server_header_echoing(req);
    const std::vector<uint8_t> new_cookie = {0xAA, 0xBB, 0xCC, 0xDD, 0x11, 0x22, 0x33, 0x44};
    const std::vector<uint8_t> cookies_out[] = {new_cookie};
    std::array<uint8_t, 16> nonce{};
    nonce.fill(0x5A);
    std::vector<uint8_t> resp =
        make_nts_response(resp_prefix, uid_field.body, cookies_out, aead, nonce);

    std::array<uint8_t, 512> scratch{};
    const result<packet_view> resp_view = parse_packet(resp);
    ASSERT_TRUE(resp_view);
    ASSERT_EQ(client.verify_response(resp_view.value(), scratch), errc::ok);
    EXPECT_EQ(cookies.count(), 1U);
    EXPECT_EQ(client.cookies_dropped(), 0U);

    // Pending cleared: a second verify without a new request is rejected.
    EXPECT_EQ(client.verify_response(resp_view.value(), scratch), errc::rejected);
}

TEST(nts_client, verify_rejects_mismatched_uid_and_legacy_mac)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng;
    nts_client client{{&aead, &cookies}};
    cookies.seed(std::array<uint8_t, 8>{1, 1, 1, 1, 1, 1, 1, 1});

    std::vector<uint8_t> req = client_header();
    req.resize(1500);
    size_t length = k_header_size;
    ASSERT_EQ(client.append_request(req, length, rng), errc::ok);
    req.resize(length);

    std::vector<uint8_t> resp_prefix = server_header_echoing(req);
    std::array<uint8_t, k_nts_unique_id_size> bad_uid{};
    bad_uid.fill(0xFF);
    const std::vector<uint8_t> cookies_out[] = {std::vector<uint8_t>{2, 2, 2, 2}};
    std::array<uint8_t, 16> nonce{};
    std::vector<uint8_t> resp = make_nts_response(resp_prefix, bad_uid, cookies_out, aead, nonce);
    std::array<uint8_t, 256> scratch{};
    ASSERT_TRUE(parse_packet(resp));
    EXPECT_EQ(client.verify_response(parse_packet(resp).value(), scratch), errc::rejected);

    // Rebuild a matching response then attach a legacy MAC trailer → rejected.
    const result<packet_view> req_view = parse_packet(req);
    extension_reader rr(req_view.value().extensions, k_header_size);
    extension_field uid_field;
    ASSERT_EQ(rr.next(uid_field), errc::ok);
    resp = make_nts_response(resp_prefix, uid_field.body, cookies_out, aead, nonce);
    resp.resize(resp.size() + 20, 0xAB); // looks like a MAC
    const result<packet_view> with_mac = parse_packet(resp);
    // May parse as mac or malformed depending on length; if present, verify must reject.
    if (with_mac && with_mac.value().mac.present)
    {
        EXPECT_EQ(client.verify_response(with_mac.value(), scratch), errc::rejected);
    }
}

TEST(nts_client, kod_matches_only_echoed_unique_id)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng{42};
    nts_client client{{&aead, &cookies}};
    cookies.seed(std::array<uint8_t, 4>{7, 7, 7, 7});

    std::vector<uint8_t> req = client_header();
    req.resize(1500);
    size_t length = k_header_size;
    ASSERT_EQ(client.append_request(req, length, rng), errc::ok);
    req.resize(length);

    const result<packet_view> req_view = parse_packet(req);
    extension_reader rr(req_view.value().extensions, k_header_size);
    extension_field uid_field;
    ASSERT_EQ(rr.next(uid_field), errc::ok);

    std::vector<uint8_t> kod = server_header_echoing(req);
    // Kiss code in reference id: NTSN
    {
        header h{};
        ASSERT_TRUE(decode_header(kod));
        h = decode_header(kod).value();
        h.stratum = 0;
        h.reference_id = ascii_id("NTSN");
        EXPECT_EQ(encode_header(h, kod), errc::ok);
    }
    size_t kod_len = kod.size();
    kod.resize(512);
    ASSERT_EQ(append_extension(std::span<uint8_t>{kod}, kod_len, field_type::unique_identifier,
                               uid_field.body, k_min_last_extension_size),
              errc::ok);
    kod.resize(kod_len);
    ASSERT_TRUE(parse_packet(kod));
    EXPECT_TRUE(client.kod_matches(parse_packet(kod).value()));

    // Wrong UID → no match.
    std::array<uint8_t, k_nts_unique_id_size> other{};
    other.fill(3);
    kod = server_header_echoing(req);
    {
        header h = decode_header(kod).value();
        h.stratum = 0;
        h.reference_id = ascii_id("NTSN");
        EXPECT_EQ(encode_header(h, kod), errc::ok);
    }
    kod_len = kod.size();
    kod.resize(512);
    ASSERT_EQ(append_extension(std::span<uint8_t>{kod}, kod_len, field_type::unique_identifier,
                               other, k_min_last_extension_size),
              errc::ok);
    kod.resize(kod_len);
    EXPECT_FALSE(client.kod_matches(parse_packet(kod).value()));
}

TEST(nts_client, full_cookie_store_counts_dropped_refills)
{
    toy_aead aead;
    toy_cookies cookies;
    cookies.capacity = 1;
    test_random rng;
    nts_client client{{&aead, &cookies}};
    cookies.seed(std::array<uint8_t, 4>{1, 2, 3, 4});

    std::vector<uint8_t> req = client_header();
    req.resize(1500);
    size_t length = k_header_size;
    ASSERT_EQ(client.append_request(req, length, rng), errc::ok);
    req.resize(length);

    const result<packet_view> req_view = parse_packet(req);
    extension_reader rr(req_view.value().extensions, k_header_size);
    extension_field uid_field;
    ASSERT_EQ(rr.next(uid_field), errc::ok);

    // Store is empty after take; put one cookie then drop the second.
    cookies.capacity = 1;
    const std::vector<uint8_t> cookies_out[] = {std::vector<uint8_t>{5, 5, 5, 5},
                                                std::vector<uint8_t>{6, 6, 6, 6}};
    std::array<uint8_t, 16> nonce{};
    nonce.fill(1);
    std::vector<uint8_t> resp =
        make_nts_response(server_header_echoing(req), uid_field.body, cookies_out, aead, nonce);
    std::array<uint8_t, 512> scratch{};
    ASSERT_EQ(client.verify_response(parse_packet(resp).value(), scratch), errc::ok);
    EXPECT_EQ(cookies.count(), 1U);
    EXPECT_EQ(client.cookies_dropped(), 1U);
}

TEST(nts_client, append_rejects_cookie_extension_longer_than_65532)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng;
    nts_client client{{&aead, &cookies}};
    std::vector<uint8_t> huge(70'000, 0xCD);
    cookies.seed(huge);

    std::vector<uint8_t> buf = client_header();
    buf.resize(80'000);
    size_t length = k_header_size;
    EXPECT_EQ(client.append_request(buf, length, rng), errc::invalid_argument);
    EXPECT_FALSE(client.request_pending());
    EXPECT_EQ(length, k_header_size);
}

TEST(nts_client, verify_does_not_commit_cookies_when_encrypted_fields_are_malformed)
{
    toy_aead aead;
    toy_cookies cookies;
    test_random rng{99};
    nts_client client{{&aead, &cookies}};
    cookies.seed(std::array<uint8_t, 4>{1, 2, 3, 4});

    std::vector<uint8_t> req = client_header();
    req.resize(1500);
    size_t length = k_header_size;
    ASSERT_EQ(client.append_request(req, length, rng), errc::ok);
    req.resize(length);

    const result<packet_view> req_view = parse_packet(req);
    extension_reader rr(req_view.value().extensions, k_header_size);
    extension_field uid_field;
    ASSERT_EQ(rr.next(uid_field), errc::ok);

    // Build a response whose AEAD plaintext has a good cookie then a truncated field.
    std::vector<uint8_t> pkt = server_header_echoing(req);
    size_t plen = pkt.size();
    pkt.resize(2048);
    ASSERT_EQ(append_extension(std::span<uint8_t>{pkt}, plen, field_type::unique_identifier,
                               uid_field.body),
              errc::ok);

    std::vector<uint8_t> inner(4 + 8 + 4, 0); // cookie(12) + truncated header(4)
    store_be16(inner.data(), field_type::nts_cookie);
    store_be16(inner.data() + 2, 12);
    std::memset(inner.data() + 4, 0xEE, 8);
    store_be16(inner.data() + 12, field_type::nts_cookie);
    store_be16(inner.data() + 14, 100); // claims 100 octets but only 2 remain → malformed

    const size_t nonce_len = aead.nonce_size();
    const size_t ct_len = inner.size() + aead.overhead();
    const size_t n_padded = pad4(nonce_len);
    size_t auth_total = 4U + 4U + n_padded + pad4(ct_len);
    if (auth_total < k_min_last_extension_size)
    {
        auth_total = k_min_last_extension_size;
    }
    uint8_t* f = pkt.data() + plen;
    std::memset(f, 0, auth_total);
    store_be16(f, field_type::nts_authenticator);
    store_be16(f + 2, static_cast<uint16_t>(auth_total));
    store_be16(f + 4, static_cast<uint16_t>(nonce_len));
    store_be16(f + 6, static_cast<uint16_t>(ct_len));
    std::array<uint8_t, 16> nonce{};
    nonce.fill(0x44);
    std::memcpy(f + 8, nonce.data(), nonce_len);
    std::vector<uint8_t> ct(ct_len);
    ASSERT_EQ(aead.seal(nonce, std::span<const uint8_t>{pkt.data(), plen}, inner, ct), errc::ok);
    std::memcpy(f + 8 + n_padded, ct.data(), ct_len);
    plen += auth_total;
    pkt.resize(plen);

    std::array<uint8_t, 512> scratch{};
    EXPECT_EQ(client.verify_response(parse_packet(pkt).value(), scratch), errc::malformed);
    EXPECT_EQ(cookies.count(), 0U);        // must not have committed the preceding cookie
    EXPECT_TRUE(client.request_pending()); // request still outstanding
}

} // namespace
} // namespace chronos::ntp
