// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/sha1.hpp"

#include <bit>

namespace chronos::calendar
{

void sha1::update(uint8_t byte) noexcept
{
    m_block[m_fill++] = byte;
    m_length += 8U;
    if (m_fill == m_block.size())
    {
        compress();
        m_fill = 0;
    }
}

void sha1::update(std::span<const uint8_t> data) noexcept
{
    for (const uint8_t b : data)
    {
        update(b);
    }
}

sha1::digest sha1::finish() noexcept
{
    const uint64_t bits = m_length;
    m_block[m_fill++] = 0x80U;
    if (m_fill > 56U)
    {
        while (m_fill < 64U)
        {
            m_block[m_fill++] = 0;
        }
        compress();
        m_fill = 0;
    }
    while (m_fill < 56U)
    {
        m_block[m_fill++] = 0;
    }
    for (int i = 7; i >= 0; --i)
    {
        m_block[m_fill++] = static_cast<uint8_t>(bits >> (8 * i));
    }
    compress();
    m_fill = 0;

    digest out{};
    for (std::size_t i = 0; i < 5U; ++i)
    {
        out[4 * i + 0] = static_cast<uint8_t>(m_h[i] >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(m_h[i] >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(m_h[i] >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(m_h[i]);
    }
    return out;
}

void sha1::reset() noexcept
{
    *this = sha1{};
}

void sha1::compress() noexcept
{
    std::array<uint32_t, 80> w{};
    for (std::size_t i = 0; i < 16U; ++i)
    {
        w[i] = (uint32_t{m_block[4 * i]} << 24) | (uint32_t{m_block[4 * i + 1]} << 16) |
               (uint32_t{m_block[4 * i + 2]} << 8) | uint32_t{m_block[4 * i + 3]};
    }
    for (std::size_t i = 16; i < 80U; ++i)
    {
        w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = m_h[0];
    uint32_t b = m_h[1];
    uint32_t c = m_h[2];
    uint32_t d = m_h[3];
    uint32_t e = m_h[4];
    for (std::size_t i = 0; i < 80U; ++i)
    {
        uint32_t f = 0;
        uint32_t k = 0;
        if (i < 20U)
        {
            f = (b & c) | (~b & d);
            k = 0x5A827999U;
        }
        else if (i < 40U)
        {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1U;
        }
        else if (i < 60U)
        {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCU;
        }
        else
        {
            f = b ^ c ^ d;
            k = 0xCA62C1D6U;
        }
        const uint32_t t = std::rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = std::rotl(b, 30);
        b = a;
        a = t;
    }
    m_h[0] += a;
    m_h[1] += b;
    m_h[2] += c;
    m_h[3] += d;
    m_h[4] += e;
}

} // namespace chronos::calendar
