// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/leap_file.hpp"

#include "chronos/calendar/sha1.hpp"

#include <array>

namespace chronos::calendar
{
namespace
{

constexpr int64_t k_ntp_to_posix = 2'208'988'800;

struct cursor
{
    const char* p;
    const char* end;

    [[nodiscard]] bool at_end() const noexcept
    {
        return p == end;
    }
    void skip_blanks() noexcept
    {
        while (p != end && (*p == ' ' || *p == '\t'))
        {
            ++p;
        }
    }
};

[[nodiscard]] bool is_digit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

/// Parse an unsigned decimal of at most 18 digits; feeds its digits to @p hash when given.
[[nodiscard]] bool parse_decimal(cursor& c, int64_t& out, sha1* hash) noexcept
{
    c.skip_blanks();
    int64_t v = 0;
    int digits = 0;
    while (!c.at_end() && is_digit(*c.p))
    {
        if (++digits > 18)
        {
            return false;
        }
        v = v * 10 + (*c.p - '0');
        if (hash != nullptr)
        {
            hash->update(static_cast<uint8_t>(*c.p));
        }
        ++c.p;
    }
    out = v;
    return digits > 0;
}

[[nodiscard]] bool rest_is_blank(cursor c) noexcept
{
    c.skip_blanks();
    return c.at_end();
}

[[nodiscard]] bool parse_hash_line(cursor c, std::array<uint8_t, 20>& out) noexcept
{
    for (std::size_t w = 0; w < 5U; ++w)
    {
        c.skip_blanks();
        uint32_t v = 0;
        int digits = 0;
        while (!c.at_end() && *c.p != ' ' && *c.p != '\t')
        {
            const char ch = *c.p;
            uint32_t nib = 0;
            if (ch >= '0' && ch <= '9')
            {
                nib = static_cast<uint32_t>(ch - '0');
            }
            else if (ch >= 'a' && ch <= 'f')
            {
                nib = static_cast<uint32_t>(ch - 'a' + 10);
            }
            else if (ch >= 'A' && ch <= 'F')
            {
                nib = static_cast<uint32_t>(ch - 'A' + 10);
            }
            else
            {
                return false;
            }
            if (++digits > 8)
            {
                return false;
            }
            v = (v << 4) | nib;
            ++c.p;
        }
        if (digits == 0)
        {
            return false;
        }
        out[4 * w + 0] = static_cast<uint8_t>(v >> 24);
        out[4 * w + 1] = static_cast<uint8_t>(v >> 16);
        out[4 * w + 2] = static_cast<uint8_t>(v >> 8);
        out[4 * w + 3] = static_cast<uint8_t>(v);
    }
    return rest_is_blank(c);
}

} // namespace

result<leap_file> parse_leap_seconds_list(std::span<const char> text, std::span<leap_entry> storage,
                                          leap_hash_policy policy) noexcept
{
    sha1 hash;
    sha1* const h = (policy == leap_hash_policy::ignore) ? nullptr : &hash;
    std::array<uint8_t, 20> expected{};
    bool have_updated = false;
    bool have_expires = false;
    bool have_hash = false;
    int64_t updated = 0;
    int64_t expires = 0;
    std::size_t count = 0;

    const char* p = text.data();
    const char* const end = p + text.size();
    while (p != end)
    {
        const char* eol = p;
        while (eol != end && *eol != '\n')
        {
            ++eol;
        }
        const char* line_end = eol;
        if (line_end != p && *(line_end - 1) == '\r')
        {
            --line_end;
        }
        cursor c{p, line_end};
        p = (eol == end) ? end : eol + 1;

        if (c.at_end())
        {
            continue;
        }
        if (*c.p == '#')
        {
            ++c.p;
            if (c.at_end())
            {
                continue;
            }
            const char tag = *c.p;
            ++c.p;
            if (tag == '$' || tag == '@')
            {
                bool& seen = (tag == '$') ? have_updated : have_expires;
                int64_t v = 0;
                if (seen || have_hash || !parse_decimal(c, v, h) || !rest_is_blank(c))
                {
                    return errc::malformed;
                }
                seen = true;
                (tag == '$' ? updated : expires) = v - k_ntp_to_posix;
            }
            else if (tag == 'h')
            {
                if (have_hash || !parse_hash_line(c, expected))
                {
                    return errc::malformed;
                }
                have_hash = true;
            }
            continue;
        }
        if (have_hash)
        {
            return errc::malformed; // data after the hash line is not covered by it
        }
        int64_t ntp = 0;
        int64_t dtai = 0;
        if (!parse_decimal(c, ntp, h) || !parse_decimal(c, dtai, h) || dtai > 32'767)
        {
            return errc::malformed;
        }
        c.skip_blanks();
        if (!c.at_end() && *c.p != '#')
        {
            return errc::malformed;
        }
        if (count == storage.size())
        {
            return errc::no_resources;
        }
        storage[count++] = leap_entry{ntp - k_ntp_to_posix, static_cast<int16_t>(dtai)};
    }

    if (!have_expires || count == 0)
    {
        return errc::malformed;
    }
    const result<leap_table> table =
        leap_table::create(storage.first(count), have_updated ? updated : 0, expires);
    if (!table)
    {
        return errc::malformed;
    }

    leap_file out{};
    out.table = table.value();
    out.hash_present = have_hash;
    if (h != nullptr)
    {
        if (have_hash)
        {
            out.hash_verified = (hash.finish() == expected);
            if (!out.hash_verified)
            {
                return errc::rejected;
            }
        }
        else if (policy == leap_hash_policy::require)
        {
            return errc::rejected;
        }
    }
    return out;
}

} // namespace chronos::calendar
