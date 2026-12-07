// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/packet.hpp"

#include <cstring>

namespace chronos::ntp
{
namespace
{

void store_be64(uint8_t* p, uint64_t v) noexcept
{
    store_be32(p, static_cast<uint32_t>(v >> 32U));
    store_be32(p + 4, static_cast<uint32_t>(v));
}

uint64_t load_be64(const uint8_t* p) noexcept
{
    return (static_cast<uint64_t>(load_be32(p)) << 32U) | load_be32(p + 4);
}

} // namespace

errc encode_header(const header& h, std::span<uint8_t> out) noexcept
{
    if (out.size() < k_header_size)
    {
        return errc::no_resources;
    }
    uint8_t* p = out.data();
    p[0] = static_cast<uint8_t>((static_cast<uint8_t>(h.leap) & 0x3U) << 6U |
                                (h.version & 0x7U) << 3U | (static_cast<uint8_t>(h.mode) & 0x7U));
    p[1] = h.stratum;
    p[2] = static_cast<uint8_t>(h.poll);
    p[3] = static_cast<uint8_t>(h.precision);
    store_be32(p + 4, h.root_delay.raw);
    store_be32(p + 8, h.root_dispersion.raw);
    store_be32(p + 12, h.reference_id);
    store_be64(p + 16, h.reference.raw);
    store_be64(p + 24, h.origin.raw);
    store_be64(p + 32, h.receive.raw);
    store_be64(p + 40, h.transmit.raw);
    return errc::ok;
}

result<header> decode_header(std::span<const uint8_t> in) noexcept
{
    if (in.size() < k_header_size)
    {
        return errc::malformed;
    }
    const uint8_t* p = in.data();
    header h;
    h.leap = static_cast<leap_indicator>(p[0] >> 6U);
    h.version = static_cast<uint8_t>((p[0] >> 3U) & 0x7U);
    h.mode = static_cast<ntp::mode>(p[0] & 0x7U);
    h.stratum = p[1];
    h.poll = static_cast<int8_t>(p[2]);
    h.precision = static_cast<int8_t>(p[3]);
    h.root_delay.raw = load_be32(p + 4);
    h.root_dispersion.raw = load_be32(p + 8);
    h.reference_id = load_be32(p + 12);
    h.reference.raw = load_be64(p + 16);
    h.origin.raw = load_be64(p + 24);
    h.receive.raw = load_be64(p + 32);
    h.transmit.raw = load_be64(p + 40);
    return h;
}

errc extension_reader::next(extension_field& out) noexcept
{
    if (m_failed)
    {
        return errc::malformed;
    }
    const size_t remaining = m_region.size() - m_pos;
    if (remaining == 0U)
    {
        return errc::not_found;
    }
    const size_t min_size = m_relaxed ? 4U : k_min_extension_size;
    if (remaining < min_size || remaining < 4U)
    {
        m_failed = true;
        return errc::malformed;
    }
    const uint8_t* p = m_region.data() + m_pos;
    const size_t len = load_be16(p + 2);
    if (len < min_size || (len % 4U) != 0U || len > remaining)
    {
        m_failed = true;
        return errc::malformed;
    }
    out.type = load_be16(p);
    out.whole = m_region.subspan(m_pos, len);
    out.body = m_region.subspan(m_pos + 4U, len - 4U);
    out.offset = m_base + m_pos;
    m_pos += len;
    return errc::ok;
}

result<packet_view> parse_packet(std::span<const uint8_t> in, const parse_limits& limits) noexcept
{
    if (in.size() > limits.max_packet_size)
    {
        return errc::rejected;
    }
    // Every NTP packet is a whole number of 32-bit words (RFC 5905 §7.3).
    if (in.size() < k_header_size || (in.size() % 4U) != 0U)
    {
        return errc::malformed;
    }
    const result<header> h = decode_header(in);
    if (!h)
    {
        return h.error();
    }
    packet_view v;
    v.hdr = h.value();
    v.bytes = in;

    size_t pos = k_header_size;
    uint16_t count = 0;
    while (true)
    {
        const size_t remaining = in.size() - pos;
        if (remaining == 0U)
        {
            break;
        }
        if (remaining == k_crypto_nak_size || remaining == 20U || remaining == k_max_mac_size)
        {
            v.mac.present = true;
            v.mac.key_id = load_be32(in.data() + pos);
            v.mac.digest = in.subspan(pos + 4U);
            v.mac.offset = pos;
            break;
        }
        if (remaining <= k_max_mac_size)
        {
            return errc::malformed;
        }
        const size_t len = load_be16(in.data() + pos + 2U);
        if (len < k_min_extension_size || (len % 4U) != 0U || len > remaining)
        {
            return errc::malformed;
        }
        if (count >= limits.max_extension_fields)
        {
            return errc::rejected;
        }
        ++count;
        pos += len;
    }
    // RFC 7822 §7.5.1.4: without a MAC the last extension field is at least 28 octets. Earlier
    // fields were already checked against 16 octets above.
    if (count > 0U && !v.mac.present)
    {
        extension_reader r(in.subspan(k_header_size), k_header_size);
        extension_field f;
        extension_field last;
        while (r.next(f) == errc::ok)
        {
            last = f;
        }
        if (last.whole.size() < k_min_last_extension_size)
        {
            return errc::malformed;
        }
    }
    const size_t ext_end = v.mac.present ? v.mac.offset : in.size();
    v.extensions = in.subspan(k_header_size, ext_end - k_header_size);
    v.extension_count = count;
    return v;
}

errc append_extension(std::span<uint8_t> out, size_t& length, uint16_t type,
                      std::span<const uint8_t> body, size_t min_size) noexcept
{
    size_t total = 4U + body.size();
    total = (total + 3U) & ~size_t{3U};
    if (total < min_size)
    {
        total = (min_size + 3U) & ~size_t{3U};
    }
    if (total > 65532U)
    {
        return errc::invalid_argument;
    }
    if (length > out.size() || out.size() - length < total)
    {
        return errc::no_resources;
    }
    uint8_t* p = out.data() + length;
    store_be16(p, type);
    store_be16(p + 2, static_cast<uint16_t>(total));
    if (!body.empty())
    {
        std::memcpy(p + 4, body.data(), body.size());
    }
    std::memset(p + 4 + body.size(), 0, total - 4U - body.size());
    length += total;
    return errc::ok;
}

} // namespace chronos::ntp
