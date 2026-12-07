// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// libFuzzer harness for chronos::ntp::nts_client (RFC 8915 §5 client fields).
// NTS-KE / TLS are outside Chronos; this covers append_request / verify_response /
// kod_matches with an injected deterministic AEAD and cookie store.

#include "chronos/ntp/nts.hpp"
#include "chronos/ntp/packet.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <span>
#include <vector>

namespace
{

using namespace chronos;
using namespace chronos::ntp;

class fuzz_random final : public random_source
{
public:
    [[nodiscard]] errc fill(std::span<uint8_t> out) noexcept override
    {
        for (uint8_t& b : out)
        {
            m_state = m_state * 6364136223846793005ULL + 1442695040888963407ULL;
            b = static_cast<uint8_t>(m_state >> 56U);
        }
        return errc::ok;
    }

private:
    uint64_t m_state{0x9E3779B97F4A7C15ULL};
};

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

    [[nodiscard]] errc seal(std::span<const uint8_t> nonce, std::span<const uint8_t> ad,
                            std::span<const uint8_t> plaintext, std::span<uint8_t> out) noexcept override
    {
        if (out.size() != plaintext.size() + overhead())
        {
            return errc::invalid_argument;
        }
        write_tag(nonce, ad, plaintext, out.first(overhead()));
        for (size_t i = 0; i < plaintext.size(); ++i)
        {
            out[overhead() + i] = static_cast<uint8_t>(plaintext[i] ^ stream(nonce, i));
        }
        return errc::ok;
    }

    [[nodiscard]] errc open(std::span<const uint8_t> nonce, std::span<const uint8_t> ad,
                            std::span<const uint8_t> ciphertext, std::span<uint8_t> out) noexcept override
    {
        if (ciphertext.size() < overhead() || out.size() < ciphertext.size() - overhead())
        {
            return errc::rejected;
        }
        const size_t pt_len = ciphertext.size() - overhead();
        for (size_t i = 0; i < pt_len; ++i)
        {
            out[i] = static_cast<uint8_t>(ciphertext[overhead() + i] ^ stream(nonce, i));
        }
        std::array<uint8_t, 16> expect{};
        write_tag(nonce, ad, out.first(pt_len), expect);
        if (!constant_time_equal(expect, ciphertext.first(overhead())))
        {
            return errc::rejected;
        }
        return errc::ok;
    }

private:
    static uint8_t stream(std::span<const uint8_t> nonce, size_t i) noexcept
    {
        uint8_t x = static_cast<uint8_t>(i);
        for (const uint8_t b : nonce)
        {
            x = static_cast<uint8_t>(x ^ b);
        }
        return x;
    }
    static void write_tag(std::span<const uint8_t> nonce, std::span<const uint8_t> ad,
                          std::span<const uint8_t> pt, std::span<uint8_t> out) noexcept
    {
        uint64_t h = 1469598103934665603ULL;
        auto mix = [&](std::span<const uint8_t> s) {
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
        if (jar.size() >= 8U || cookie.empty() || cookie.size() > 256U)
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

    std::deque<std::vector<uint8_t>> jar;
};

std::vector<uint8_t> client_header()
{
    header h;
    h.mode = mode::client;
    h.version = 4;
    std::vector<uint8_t> v(k_header_size);
    (void)encode_header(h, v);
    return v;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 4U)
    {
        return 0;
    }

    toy_aead aead;
    toy_cookies cookies;
    fuzz_random rng;
    nts_client client{{&aead, &cookies}};

    // Seed one cookie from the first bytes so append_request can succeed.
    const size_t cookie_len = 4U + (data[0] % 28U);
    if (cookie_len <= size)
    {
        cookies.seed(std::span<const uint8_t>{data, cookie_len});
    }
    else
    {
        const uint8_t fallback[] = {1, 2, 3, 4, 5, 6, 7, 8};
        cookies.seed(fallback);
    }

    std::vector<uint8_t> req = client_header();
    req.resize(1500);
    size_t length = k_header_size;
    const errc append_rc = client.append_request(req, length, rng);
    if (ok(append_rc))
    {
        if (length < k_header_size || length > req.size())
        {
            __builtin_trap();
        }
        req.resize(length);
        const result<packet_view> view = parse_packet(req);
        if (!view)
        {
            __builtin_trap(); // self-produced requests must parse
        }
        (void)client.kod_matches(view.value());
    }

    // Treat the remainder of the input as an untrusted response/KoD datagram.
    const std::span<const uint8_t> wire{data, size};
    const result<packet_view> resp = parse_packet(wire);
    if (resp)
    {
        std::array<uint8_t, 1500> scratch{};
        (void)client.verify_response(resp.value(), scratch);
        (void)client.kod_matches(resp.value());
        if (client.nak_received())
        {
            client.note_rekeyed();
        }
        client.clear_pending();
    }

    // Also try appending into a tiny buffer and after clearing cookies.
    cookies.jar.clear();
    length = k_header_size;
    req.assign(k_header_size, 0);
    header h;
    h.mode = mode::client;
    (void)encode_header(h, req);
    req.resize(64);
    (void)client.append_request(req, length, rng);
    return 0;
}
