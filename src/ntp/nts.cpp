// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/nts.hpp"

#include <array>
#include <cstring>
#include <span>

namespace chronos::ntp
{
namespace
{

constexpr size_t pad4(size_t n) noexcept
{
    return (n + 3U) & ~size_t{3U};
}

} // namespace

errc nts_client::append_request(std::span<uint8_t> buffer, size_t& length,
                                random_source& rng) noexcept
{
    if (!configured())
    {
        return errc::invalid_state;
    }
    nts_aead& aead = *m_binding.aead;
    nts_cookie_store& cookies = *m_binding.cookies;
    const size_t start = length;
    m_pending = false;

    // Unique Identifier (authenticated, not encrypted).
    errc e = rng.fill(m_uid);
    if (!ok(e))
    {
        return e;
    }
    e = append_extension(buffer, length, field_type::unique_identifier, m_uid);
    if (!ok(e))
    {
        length = start;
        return e;
    }

    // Cookie: taken straight into the field body to avoid a second buffer.
    if (length > buffer.size() || buffer.size() - length < 4U + k_min_extension_size)
    {
        length = start;
        return errc::no_resources;
    }
    const size_t cookie_field = length;
    const result<size_t> taken = cookies.take(buffer.subspan(cookie_field + 4U));
    if (!taken)
    {
        length = start;
        return taken.error();
    }
    const size_t cookie_len = taken.value();
    const size_t cookie_total =
        pad4(4U + cookie_len) < k_min_extension_size ? k_min_extension_size : pad4(4U + cookie_len);
    // NTP extension Length is 16-bit and must be <= 65532 (RFC 7822); truncating would advertise
    // the wrong size and desynchronise the parser from the bytes actually written.
    if (cookie_total > 65532U)
    {
        length = start;
        return errc::invalid_argument;
    }
    if (cookie_field + cookie_total > buffer.size())
    {
        length = start;
        return errc::no_resources;
    }
    store_be16(buffer.data() + cookie_field, field_type::nts_cookie);
    store_be16(buffer.data() + cookie_field + 2U, static_cast<uint16_t>(cookie_total));
    std::memset(buffer.data() + cookie_field + 4U + cookie_len, 0, cookie_total - 4U - cookie_len);
    length += cookie_total;

    // Authenticator size, needed to bound the placeholders.
    const size_t nonce_len = aead.nonce_size();
    const size_t n_max = aead.max_nonce_size();
    const size_t n_req = pad4(n_max < 16U ? n_max : 16U);
    const size_t n_padded = pad4(nonce_len);
    const size_t extra_pad = (n_padded < n_req) ? (n_req - n_padded) : 0U;
    const size_t ct_len = aead.overhead();
    size_t auth_total = 4U + 4U + n_padded + pad4(ct_len) + extra_pad;
    if (auth_total < k_min_last_extension_size)
    {
        auth_total = k_min_last_extension_size;
    }
    if (nonce_len == 0U || nonce_len > 255U || ct_len > 1024U)
    {
        length = start;
        return errc::not_supported;
    }

    // Placeholders so that cookies held after the response reach the target (RFC 8915 §5.7),
    // fewer if they would not fit.
    const size_t held = cookies.count();
    size_t wanted = (held + 1U < k_nts_cookie_target) ? (k_nts_cookie_target - held - 1U) : 0U;
    if (wanted > k_nts_max_placeholders)
    {
        wanted = k_nts_max_placeholders;
    }
    while (wanted > 0U && length + wanted * cookie_total + auth_total > buffer.size())
    {
        --wanted;
    }
    for (size_t i = 0; i < wanted; ++i)
    {
        if (length + cookie_total > buffer.size())
        {
            break;
        }
        store_be16(buffer.data() + length, field_type::nts_cookie_placeholder);
        store_be16(buffer.data() + length + 2U, static_cast<uint16_t>(cookie_total));
        std::memset(buffer.data() + length + 4U, 0, cookie_total - 4U);
        length += cookie_total;
    }

    // Authenticator: nonce length, ciphertext length, nonce, ciphertext (tag only: nothing is
    // encrypted in requests), additional padding.
    if (length + auth_total > buffer.size())
    {
        length = start;
        return errc::no_resources;
    }
    uint8_t* f = buffer.data() + length;
    std::memset(f, 0, auth_total);
    store_be16(f, field_type::nts_authenticator);
    store_be16(f + 2, static_cast<uint16_t>(auth_total));
    store_be16(f + 4, static_cast<uint16_t>(nonce_len));
    store_be16(f + 6, static_cast<uint16_t>(ct_len));
    const std::span<uint8_t> nonce{f + 8, nonce_len};
    e = rng.fill(nonce);
    if (!ok(e))
    {
        length = start;
        return e;
    }
    const std::span<uint8_t> ct{f + 8 + n_padded, ct_len};
    e = aead.seal(nonce, buffer.first(length), std::span<const uint8_t>{}, ct);
    if (!ok(e))
    {
        length = start;
        return e;
    }
    length += auth_total;
    m_pending = true;
    return errc::ok;
}

bool nts_client::uid_matches(std::span<const uint8_t> body) const noexcept
{
    if (!m_pending || body.size() < k_nts_unique_id_size)
    {
        return false;
    }
    // Body is the identifier plus zero padding; only the identifier we sent can match.
    return constant_time_equal(body.first(k_nts_unique_id_size), m_uid) &&
           body.size() == k_nts_unique_id_size;
}

bool nts_client::kod_matches(const packet_view& packet) const noexcept
{
    extension_reader r(packet.extensions, k_header_size);
    extension_field f;
    while (r.next(f) == errc::ok)
    {
        if (f.type == field_type::unique_identifier && uid_matches(f.body))
        {
            return true;
        }
    }
    return false;
}

errc nts_client::verify_response(const packet_view& packet, std::span<uint8_t> scratch) noexcept
{
    if (!configured() || !m_pending)
    {
        return errc::rejected;
    }
    if (packet.mac.present)
    {
        return errc::rejected; // NTS packets carry no legacy MAC trailer.
    }
    extension_reader r(packet.extensions, k_header_size);
    extension_field f;
    bool uid_ok = false;
    int uid_count = 0;
    extension_field auth;
    bool have_auth = false;
    errc e = errc::ok;
    while ((e = r.next(f)) == errc::ok)
    {
        if (f.type == field_type::nts_authenticator)
        {
            if (have_auth)
            {
                return errc::rejected;
            }
            auth = f;
            have_auth = true;
            // Fields after the authenticator are neither encrypted nor authenticated: ignored.
            break;
        }
        if (f.type == field_type::unique_identifier)
        {
            ++uid_count;
            uid_ok = uid_matches(f.body);
        }
    }
    if (e == errc::malformed)
    {
        return errc::malformed;
    }
    if (!have_auth || uid_count != 1 || !uid_ok)
    {
        return errc::rejected;
    }

    const std::span<const uint8_t> body = auth.body;
    if (body.size() < 4U)
    {
        return errc::malformed;
    }
    const size_t nonce_len = load_be16(body.data());
    const size_t ct_len = load_be16(body.data() + 2);
    if (nonce_len == 0U || 4U + pad4(nonce_len) + pad4(ct_len) > body.size())
    {
        return errc::malformed;
    }
    nts_aead& aead = *m_binding.aead;
    if (ct_len < aead.overhead() || ct_len - aead.overhead() > scratch.size())
    {
        return errc::rejected;
    }
    const size_t pt_len = ct_len - aead.overhead();
    const std::span<uint8_t> plaintext = scratch.first(pt_len);
    e = aead.open(body.subspan(4, nonce_len), packet.bytes.first(auth.offset),
                  body.subspan(4U + pad4(nonce_len), ct_len), plaintext);
    if (!ok(e))
    {
        return errc::rejected;
    }

    // Authenticated: harvest cookies from the encrypted fields (RFC 8915 §5.6 relaxed lengths).
    // Two-pass so a trailing malformed field cannot leave the cookie store mutated while
    // pending stays true (caller would retry with a half-updated jar).
    std::array<std::span<const uint8_t>, k_nts_cookie_target> harvested{};
    size_t harvested_n = 0;
    extension_reader inner(plaintext, 0, true);
    while ((e = inner.next(f)) == errc::ok)
    {
        if (f.type == field_type::nts_cookie && !f.body.empty())
        {
            if (harvested_n < harvested.size())
            {
                harvested[harvested_n++] = f.body;
            }
            else
            {
                ++m_cookies_dropped;
            }
        }
    }
    if (e == errc::malformed)
    {
        return errc::malformed;
    }
    for (size_t i = 0; i < harvested_n; ++i)
    {
        // A full store only loses a spare cookie; count it for diagnostics.
        if (!ok(m_binding.cookies->put(harvested[i])))
        {
            ++m_cookies_dropped;
        }
    }
    m_pending = false;
    m_nak = false;
    return errc::ok;
}

} // namespace chronos::ntp
