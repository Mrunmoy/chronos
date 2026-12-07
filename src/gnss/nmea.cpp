// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/nmea.hpp"

#include "chronos/core/detail/civil.hpp"

namespace chronos::gnss::nmea
{
namespace
{

using field = std::span<const char>;

// GSA has the most fields of the supported sentences: tag + 18.
constexpr std::size_t k_max_fields = 20;

struct field_list
{
    std::array<field, k_max_fields> f{};
    std::size_t count{0};
};

[[nodiscard]] constexpr bool is_digit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

[[nodiscard]] constexpr int hex_value(char c) noexcept
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    return -1;
}

[[nodiscard]] bool all_digits(field f) noexcept
{
    for (const char c : f)
    {
        if (!is_digit(c))
        {
            return false;
        }
    }
    return true;
}

/// Unsigned decimal of exactly min..max digits.
[[nodiscard]] bool parse_uint(field f, std::size_t min_digits, std::size_t max_digits,
                              uint32_t& out) noexcept
{
    if (f.size() < min_digits || f.size() > max_digits || f.empty() || !all_digits(f))
    {
        return false;
    }
    uint32_t v = 0;
    for (const char c : f)
    {
        v = v * 10U + static_cast<uint32_t>(c - '0');
    }
    out = v;
    return true;
}

/// "[-]digits[.digits]" or "[-].digits"; at least one digit overall; empty allowed when told.
[[nodiscard]] bool is_decimal(field f, bool allow_sign, bool allow_empty) noexcept
{
    if (f.empty())
    {
        return allow_empty;
    }
    std::size_t i = 0;
    if (allow_sign && (f[0] == '-' || f[0] == '+'))
    {
        i = 1;
    }
    std::size_t digits = 0;
    bool dot = false;
    for (; i < f.size(); ++i)
    {
        if (is_digit(f[i]))
        {
            ++digits;
        }
        else if (f[i] == '.' && !dot)
        {
            dot = true;
        }
        else
        {
            return false;
        }
    }
    return digits > 0U;
}

[[nodiscard]] bool is_one_of(field f, const char* set, bool allow_empty, char& out) noexcept
{
    if (f.empty())
    {
        out = '\0';
        return allow_empty;
    }
    if (f.size() != 1U)
    {
        return false;
    }
    for (const char* p = set; *p != '\0'; ++p)
    {
        if (*p == f[0])
        {
            out = f[0];
            return true;
        }
    }
    return false;
}

/// "hhmmss" or "hhmmss.f{1,9}". Empty -> has = false.
[[nodiscard]] bool parse_time(field f, bool& has, time_of_day& t) noexcept
{
    has = false;
    if (f.empty())
    {
        return true;
    }
    if (f.size() < 6U || !all_digits(f.first(6)))
    {
        return false;
    }
    const auto dd = [&](std::size_t i) {
        return static_cast<uint32_t>((f[i] - '0') * 10 + (f[i + 1U] - '0'));
    };
    const uint32_t hh = dd(0);
    const uint32_t mm = dd(2);
    const uint32_t ss = dd(4);
    if (hh > 23U || mm > 59U || ss > 60U)
    {
        return false;
    }
    uint32_t ns = 0;
    uint8_t digits = 0;
    if (f.size() > 6U)
    {
        const field frac = f.subspan(7);
        if (f[6] != '.' || frac.empty() || frac.size() > 9U || !all_digits(frac))
        {
            return false;
        }
        for (const char c : frac)
        {
            ns = ns * 10U + static_cast<uint32_t>(c - '0');
        }
        for (std::size_t i = frac.size(); i < 9U; ++i)
        {
            ns *= 10U;
        }
        digits = static_cast<uint8_t>(frac.size());
    }
    t = time_of_day{static_cast<uint8_t>(hh), static_cast<uint8_t>(mm),
                    static_cast<uint8_t>(ss), ns, digits};
    has = true;
    return true;
}

/// Latitude/longitude value plus hemisphere: both empty or both valid.
[[nodiscard]] bool check_position(field value, field hemi, const char* hemis) noexcept
{
    char h = '\0';
    if (value.empty() && hemi.empty())
    {
        return true;
    }
    return is_decimal(value, false, false) && is_one_of(hemi, hemis, false, h);
}

[[nodiscard]] bool split(std::span<const char> body, field_list& out) noexcept
{
    std::size_t start = 0;
    for (std::size_t i = 0; i <= body.size(); ++i)
    {
        if (i == body.size() || body[i] == ',')
        {
            if (out.count == k_max_fields)
            {
                return false;
            }
            out.f[out.count++] = body.subspan(start, i - start);
            start = i + 1U;
        }
    }
    return true;
}

[[nodiscard]] errc parse_rmc(const field_list& l, rmc_data& r) noexcept
{
    // tag + 11 (pre-2.3), 12 (2.3 mode), 13 (4.1 nav status)
    if (l.count < 12U || l.count > 14U)
    {
        return errc::malformed;
    }
    char ew = '\0';
    if (!parse_time(l.f[1], r.has_time, r.time) || !is_one_of(l.f[2], "AV", false, r.status) ||
        !check_position(l.f[3], l.f[4], "NS") || !check_position(l.f[5], l.f[6], "EW") ||
        !is_decimal(l.f[7], false, true) || !is_decimal(l.f[8], false, true) ||
        !is_decimal(l.f[10], false, true) || !is_one_of(l.f[11], "EW", true, ew))
    {
        return errc::malformed;
    }
    if (!l.f[9].empty())
    {
        uint32_t ddmmyy = 0;
        if (!parse_uint(l.f[9], 6, 6, ddmmyy))
        {
            return errc::malformed;
        }
        const uint32_t d = ddmmyy / 10'000U;
        const uint32_t m = (ddmmyy / 100U) % 100U;
        if (m < 1U || m > 12U || d < 1U || d > 31U)
        {
            return errc::malformed;
        }
        r.has_date = true;
        r.day = static_cast<uint8_t>(d);
        r.month = static_cast<uint8_t>(m);
        r.year2 = static_cast<uint8_t>(ddmmyy % 100U);
    }
    if (l.count >= 13U && !is_one_of(l.f[12], "ACDEFMNPRSU", true, r.mode))
    {
        return errc::malformed;
    }
    if (l.count == 14U && !is_one_of(l.f[13], "ABCDEFGHIJKLMNOPQRSTUVWXYZ", true, r.nav_status))
    {
        return errc::malformed;
    }
    return errc::ok;
}

[[nodiscard]] errc parse_zda(const field_list& l, zda_data& z) noexcept
{
    if (l.count != 7U || !parse_time(l.f[1], z.has_time, z.time))
    {
        return errc::malformed;
    }
    const bool any_date = !l.f[2].empty() || !l.f[3].empty() || !l.f[4].empty();
    if (any_date)
    {
        uint32_t d = 0;
        uint32_t m = 0;
        uint32_t y = 0;
        if (!parse_uint(l.f[2], 2, 2, d) || !parse_uint(l.f[3], 2, 2, m) ||
            !parse_uint(l.f[4], 4, 4, y) || !core::detail::is_valid_date(y, m, d))
        {
            return errc::malformed;
        }
        z.has_date = true;
        z.day = static_cast<uint8_t>(d);
        z.month = static_cast<uint8_t>(m);
        z.year = static_cast<uint16_t>(y);
    }
    const field zh = l.f[5];
    const field zm = l.f[6];
    if (zh.empty() != zm.empty())
    {
        return errc::malformed;
    }
    if (!zh.empty())
    {
        const bool neg = zh[0] == '-';
        const field digits = (zh[0] == '-' || zh[0] == '+') ? zh.subspan(1) : zh;
        uint32_t h = 0;
        uint32_t mi = 0;
        if (!parse_uint(digits, 1, 2, h) || h > 13U || !parse_uint(zm, 2, 2, mi) || mi > 59U)
        {
            return errc::malformed;
        }
        z.has_zone = true;
        z.zone_hours = static_cast<int8_t>(neg ? -static_cast<int32_t>(h) : static_cast<int32_t>(h));
        z.zone_minutes = static_cast<uint8_t>(mi);
    }
    return errc::ok;
}

[[nodiscard]] errc parse_gga(const field_list& l, gga_data& g) noexcept
{
    if (l.count < 13U || l.count > 16U)
    {
        return errc::malformed;
    }
    uint32_t quality = 0;
    char unit = '\0';
    if (!parse_time(l.f[1], g.has_time, g.time) || !check_position(l.f[2], l.f[3], "NS") ||
        !check_position(l.f[4], l.f[5], "EW") || !parse_uint(l.f[6], 1, 1, quality) ||
        quality > 8U || !is_decimal(l.f[8], false, true) || !is_decimal(l.f[9], true, true) ||
        !is_one_of(l.f[10], "M", true, unit) || !is_decimal(l.f[11], true, true) ||
        !is_one_of(l.f[12], "M", true, unit))
    {
        return errc::malformed;
    }
    g.quality = static_cast<uint8_t>(quality);
    if (!l.f[7].empty())
    {
        uint32_t sats = 0;
        if (!parse_uint(l.f[7], 1, 2, sats))
        {
            return errc::malformed;
        }
        g.has_satellites = true;
        g.satellites = static_cast<uint8_t>(sats);
    }
    uint32_t station = 0;
    if ((l.count > 13U && !is_decimal(l.f[13], false, true)) ||
        (l.count > 14U && !l.f[14].empty() && (!parse_uint(l.f[14], 1, 4, station) || station > 1023U)) ||
        (l.count > 15U && !l.f[15].empty()))
    {
        return errc::malformed;
    }
    return errc::ok;
}

[[nodiscard]] errc parse_gsa(const field_list& l, gsa_data& g) noexcept
{
    if (l.count < 18U || l.count > 19U)
    {
        return errc::malformed;
    }
    uint32_t mode = 0;
    if (!is_one_of(l.f[1], "AM", true, g.selection) || !parse_uint(l.f[2], 1, 1, mode) ||
        mode < 1U || mode > 3U)
    {
        return errc::malformed;
    }
    g.fix_mode = static_cast<uint8_t>(mode);
    uint32_t prn = 0;
    for (std::size_t i = 3; i <= 14U; ++i)
    {
        if (!l.f[i].empty() && !parse_uint(l.f[i], 1, 3, prn))
        {
            return errc::malformed;
        }
    }
    for (std::size_t i = 15; i <= 17U; ++i)
    {
        if (!is_decimal(l.f[i], false, true))
        {
            return errc::malformed;
        }
    }
    if (l.count == 19U && !l.f[18].empty())
    {
        if (l.f[18].size() != 1U || hex_value(l.f[18][0]) < 0)
        {
            return errc::malformed;
        }
        g.has_system_id = true;
        g.system_id = static_cast<uint8_t>(hex_value(l.f[18][0]));
    }
    return errc::ok;
}

[[nodiscard]] bool tag_is(field tag, std::size_t at, const char* s) noexcept
{
    return tag[at] == s[0] && tag[at + 1U] == s[1] && (s[2] == '\0' || tag[at + 2U] == s[2]);
}

} // namespace

result<sentence> parse(std::span<const char> text) noexcept
{
    // Minimum "$TTSSS*hh".
    if (text.size() < 9U || text.size() > k_max_text || text[0] != '$')
    {
        return errc::malformed;
    }
    const std::size_t star = text.size() - 3U;
    if (text[star] != '*')
    {
        return errc::malformed;
    }
    const int hi = hex_value(text[star + 1U]);
    const int lo = hex_value(text[star + 2U]);
    if (hi < 0 || lo < 0)
    {
        return errc::malformed;
    }
    const std::span<const char> body = text.subspan(1, star - 1U);
    unsigned sum = 0;
    for (const char c : body)
    {
        if (c < 0x20 || c > 0x7E || c == '$' || c == '*' || c == '!')
        {
            return errc::malformed;
        }
        sum ^= static_cast<unsigned char>(c);
    }

    field_list l;
    // Tags: talker + type (5 letters) or proprietary 'P' + vendor + type; both upper-case
    // alphanumeric. Only 5-letter tags can be supported.
    if (!split(body, l) || l.f[0].size() < 2U || l.f[0].size() > 10U)
    {
        return errc::malformed;
    }
    for (const char c : l.f[0])
    {
        if (!((c >= 'A' && c <= 'Z') || is_digit(c)))
        {
            return errc::malformed;
        }
    }
    if (sum != static_cast<unsigned>(hi * 16 + lo))
    {
        return errc::rejected;
    }
    if (l.f[0].size() != 5U)
    {
        return errc::not_supported;
    }

    sentence s;
    const field tag = l.f[0];
    if (tag_is(tag, 0, "GP"))
    {
        s.source = talker::gp;
    }
    else if (tag_is(tag, 0, "GN"))
    {
        s.source = talker::gn;
    }
    else if (tag_is(tag, 0, "GL"))
    {
        s.source = talker::gl;
    }
    else if (tag_is(tag, 0, "GA"))
    {
        s.source = talker::ga;
    }
    else if (tag_is(tag, 0, "BD"))
    {
        s.source = talker::bd;
    }
    else if (tag_is(tag, 0, "GB"))
    {
        s.source = talker::gb;
    }
    else
    {
        return errc::not_supported;
    }

    errc e = errc::not_supported;
    if (tag_is(tag, 2, "RMC"))
    {
        s.type = sentence_type::rmc;
        e = parse_rmc(l, s.rmc);
    }
    else if (tag_is(tag, 2, "ZDA"))
    {
        s.type = sentence_type::zda;
        e = parse_zda(l, s.zda);
    }
    else if (tag_is(tag, 2, "GGA"))
    {
        s.type = sentence_type::gga;
        e = parse_gga(l, s.gga);
    }
    else if (tag_is(tag, 2, "GSA"))
    {
        s.type = sentence_type::gsa;
        e = parse_gsa(l, s.gsa);
    }
    if (e != errc::ok)
    {
        return e;
    }
    return s;
}

// ── framer ──────────────────────────────────────────────────────

void framer::reset() noexcept
{
    m_state = state::idle;
    m_length = 0;
    m_complete_length = 0;
}

void framer::begin(monotonic_time received) noexcept
{
    m_buffer[0] = '$';
    m_length = 1;
    m_start = received;
    m_state = state::body;
}

framer::event framer::complete() noexcept
{
    m_complete_length = m_length;
    m_complete_start = m_start;
    m_length = 0;
    m_state = state::idle;
    ++m_counters.sentences;
    return event::sentence;
}

framer::event framer::push(char c, monotonic_time received) noexcept
{
    m_complete_length = 0;
    switch (m_state)
    {
    case state::idle:
        if (c == '$')
        {
            begin(received);
        }
        else
        {
            ++m_counters.noise_bytes;
        }
        return event::none;
    case state::body:
        if (c == '\r')
        {
            m_state = state::cr_seen;
            return event::none;
        }
        if (c == '\n')
        {
            return complete();
        }
        if (c == '$')
        {
            ++m_counters.aborted;
            begin(received);
            return event::aborted;
        }
        if (c < 0x20 || c > 0x7E)
        {
            ++m_counters.bad_bytes;
            m_state = state::idle;
            return event::bad_byte;
        }
        if (m_length == m_buffer.size())
        {
            ++m_counters.overflows;
            m_state = state::idle;
            return event::overflow;
        }
        m_buffer[m_length++] = c;
        return event::none;
    case state::cr_seen:
        if (c == '\n')
        {
            return complete();
        }
        ++m_counters.bad_terminators;
        if (c == '$')
        {
            begin(received);
        }
        else
        {
            m_state = state::idle;
        }
        return event::bad_terminator;
    }
    return event::none;
}

} // namespace chronos::gnss::nmea
