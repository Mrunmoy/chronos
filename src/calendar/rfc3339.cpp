// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/rfc3339.hpp"

#include <array>
#include <cstring>

namespace chronos::calendar
{
namespace
{

// ── scanning ────────────────────────────────────────────────────

struct scanner
{
    const char* p;
    const char* end;

    [[nodiscard]] bool done() const noexcept
    {
        return p == end;
    }
    [[nodiscard]] bool peek(char c) const noexcept
    {
        return p != end && *p == c;
    }
    [[nodiscard]] bool eat(char c) noexcept
    {
        if (peek(c))
        {
            ++p;
            return true;
        }
        return false;
    }
    /// Count of consecutive digits starting at p (not consumed).
    [[nodiscard]] std::size_t digit_run() const noexcept
    {
        const char* q = p;
        while (q != end && *q >= '0' && *q <= '9')
        {
            ++q;
        }
        return static_cast<std::size_t>(q - p);
    }
    /// Exactly @p n digits.
    [[nodiscard]] bool digits(std::size_t n, uint32_t& out) noexcept
    {
        if (static_cast<std::size_t>(end - p) < n)
        {
            return false;
        }
        uint32_t v = 0;
        for (std::size_t i = 0; i < n; ++i)
        {
            const char c = p[i];
            if (c < '0' || c > '9')
            {
                return false;
            }
            v = v * 10U + static_cast<uint32_t>(c - '0');
        }
        p += n;
        out = v;
        return true;
    }
};

[[nodiscard]] scanner make_scanner(std::span<const char> text) noexcept
{
    return scanner{text.data(), text.data() + text.size()};
}

[[nodiscard]] bool is_alpha(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
[[nodiscard]] bool is_digit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

/// '.' or ',' (if @p comma) then 1*DIGIT. Keeps 9 digits, truncates the rest.
[[nodiscard]] errc parse_fraction(scanner& s, bool comma, date_time& t) noexcept
{
    if (!(s.eat('.') || (comma && s.eat(','))))
    {
        return errc::ok;
    }
    std::size_t n = 0;
    uint32_t ns = 0;
    while (!s.done() && is_digit(*s.p))
    {
        if (n < 9U)
        {
            ns = ns * 10U + static_cast<uint32_t>(*s.p - '0');
        }
        else
        {
            t.fraction_truncated = true;
        }
        ++n;
        ++s.p;
    }
    if (n == 0U)
    {
        return errc::malformed;
    }
    const std::size_t kept = n < 9U ? n : 9U;
    for (std::size_t i = kept; i < 9U; ++i)
    {
        ns *= 10U;
    }
    t.local.nanosecond = ns;
    t.fraction_digits = static_cast<uint8_t>(kept);
    return errc::ok;
}

[[nodiscard]] errc check_offset_fields(uint32_t hh, uint32_t mm) noexcept
{
    return (hh > 23U || mm > 59U) ? errc::invalid_argument : errc::ok;
}

void set_numeric_offset(utc_offset& o, bool negative, uint32_t hh, uint32_t mm) noexcept
{
    const auto minutes = static_cast<int16_t>(hh * 60U + mm);
    if (negative && minutes == 0)
    {
        o = utc_offset{offset_kind::minus_zero, 0};
        return;
    }
    o = utc_offset{offset_kind::numeric, static_cast<int16_t>(negative ? -minutes : minutes)};
}

/// Field and leap-second placement checks shared by every parser.
[[nodiscard]] errc validate(const date_time& t) noexcept
{
    const civil_time& l = t.local;
    if (!is_valid(l, true))
    {
        return errc::invalid_argument;
    }
    if (l.second == 60U)
    {
        const int32_t local_min = int32_t{l.hour} * 60 + int32_t{l.minute};
        const int32_t utc_min = local_min - t.offset.seconds() / 60;
        if (((utc_min % 1440) + 1440) % 1440 != 1439)
        {
            return errc::invalid_argument;
        }
    }
    return errc::ok;
}

// ── RFC 3339 ────────────────────────────────────────────────────

[[nodiscard]] errc parse_rfc3339_prefix(scanner& s, const rfc3339_options& o, date_time& t) noexcept
{
    uint32_t y = 0;
    uint32_t mo = 0;
    uint32_t d = 0;
    uint32_t h = 0;
    uint32_t mi = 0;
    uint32_t se = 0;
    if (!s.digits(4, y) || !s.eat('-') || !s.digits(2, mo) || !s.eat('-') || !s.digits(2, d))
    {
        return errc::malformed;
    }
    if (!(s.eat('T') || (o.allow_lowercase && s.eat('t')) ||
          (o.allow_space_separator && s.eat(' '))))
    {
        return errc::malformed;
    }
    if (!s.digits(2, h) || !s.eat(':') || !s.digits(2, mi) || !s.eat(':') || !s.digits(2, se))
    {
        return errc::malformed;
    }
    t = date_time{};
    t.local = civil_time{y,
                         static_cast<uint8_t>(mo),
                         static_cast<uint8_t>(d),
                         static_cast<uint8_t>(h),
                         static_cast<uint8_t>(mi),
                         static_cast<uint8_t>(se),
                         0};
    const errc fe = parse_fraction(s, false, t);
    if (fe != errc::ok)
    {
        return fe;
    }
    if (s.eat('Z') || (o.allow_lowercase && s.eat('z')))
    {
        t.offset = utc_offset{offset_kind::z, 0};
    }
    else
    {
        const bool neg = s.peek('-');
        if (!(s.eat('+') || s.eat('-')))
        {
            return errc::malformed;
        }
        uint32_t oh = 0;
        uint32_t om = 0;
        if (!s.digits(2, oh) || !s.eat(':') || !s.digits(2, om))
        {
            return errc::malformed;
        }
        const errc oe = check_offset_fields(oh, om);
        if (oe != errc::ok)
        {
            return oe;
        }
        set_numeric_offset(t.offset, neg, oh, om);
    }
    return validate(t);
}

// ── RFC 9557 suffix elements ────────────────────────────────────

struct element
{
    bool critical{false};
    bool is_tag{false};
    std::span<const char> key{};   // tag key, or whole zone content
    std::span<const char> value{}; // tag values
};

[[nodiscard]] bool valid_zone_name(std::span<const char> n) noexcept
{
    std::size_t part_start = 0;
    for (std::size_t i = 0; i <= n.size(); ++i)
    {
        if (i == n.size() || n[i] == '/')
        {
            const std::size_t len = i - part_start;
            if (len == 0U)
            {
                return false;
            }
            const char first = n[part_start];
            if (!(is_alpha(first) || first == '.' || first == '_'))
            {
                return false;
            }
            if ((len == 1U && first == '.') ||
                (len == 2U && first == '.' && n[part_start + 1] == '.'))
            {
                return false;
            }
            part_start = i + 1;
            continue;
        }
        const char c = n[i];
        if (!(is_alpha(c) || is_digit(c) || c == '.' || c == '_' || c == '-' || c == '+'))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool valid_key(std::span<const char> k) noexcept
{
    if (k.empty() || !((k[0] >= 'a' && k[0] <= 'z') || k[0] == '_'))
    {
        return false;
    }
    for (const char c : k)
    {
        if (!((c >= 'a' && c <= 'z') || c == '_' || is_digit(c) || c == '-'))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool valid_values(std::span<const char> v) noexcept
{
    std::size_t run = 0;
    for (const char c : v)
    {
        if (c == '-')
        {
            if (run == 0U)
            {
                return false;
            }
            run = 0;
        }
        else if (is_alpha(c) || is_digit(c))
        {
            ++run;
        }
        else
        {
            return false;
        }
    }
    return run > 0U;
}

/// Parse "+hh:mm" / "-hh:mm" exactly (zone suffix numeric offset).
[[nodiscard]] bool parse_zone_offset(std::span<const char> z, int16_t& minutes,
                                     errc& range) noexcept
{
    scanner s = make_scanner(z);
    const bool neg = s.peek('-');
    uint32_t hh = 0;
    uint32_t mm = 0;
    if (!(s.eat('+') || s.eat('-')) || !s.digits(2, hh) || !s.eat(':') || !s.digits(2, mm) ||
        !s.done())
    {
        return false;
    }
    range = check_offset_fields(hh, mm);
    const auto m = static_cast<int16_t>(hh * 60U + mm);
    minutes = static_cast<int16_t>(neg ? -m : m);
    return true;
}

/// Next bracketed element. @return ok, or malformed.
[[nodiscard]] errc next_element(scanner& s, element& e) noexcept
{
    if (!s.eat('['))
    {
        return errc::malformed;
    }
    e = element{};
    e.critical = s.eat('!');
    const char* start = s.p;
    const char* eq = nullptr;
    while (!s.done() && *s.p != ']')
    {
        if (*s.p == '[')
        {
            return errc::malformed;
        }
        if (*s.p == '=' && eq == nullptr)
        {
            eq = s.p;
        }
        ++s.p;
    }
    if (!s.eat(']'))
    {
        return errc::malformed;
    }
    const char* stop = s.p - 1;
    if (eq == nullptr)
    {
        e.is_tag = false;
        e.key = std::span<const char>{start, static_cast<std::size_t>(stop - start)};
        return e.key.empty() ? errc::malformed : errc::ok;
    }
    e.is_tag = true;
    e.key = std::span<const char>{start, static_cast<std::size_t>(eq - start)};
    e.value = std::span<const char>{eq + 1, static_cast<std::size_t>(stop - eq - 1)};
    return (valid_key(e.key) && valid_values(e.value)) ? errc::ok : errc::malformed;
}

[[nodiscard]] bool same(std::span<const char> a, std::span<const char> b) noexcept
{
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
}

// ── ISO 8601 ────────────────────────────────────────────────────

/// Parse a date; sets @p basic to the format used.
[[nodiscard]] errc parse_iso_date(scanner& s, civil_date& out, bool& basic) noexcept
{
    int64_t year = 0;
    bool expanded = false;
    if (s.peek('+') || s.peek('-'))
    {
        const bool neg = s.peek('-');
        ++s.p;
        const std::size_t n = s.digit_run();
        if (n < 4U || n > 13U)
        {
            return errc::malformed;
        }
        for (std::size_t i = 0; i < n; ++i)
        {
            year = year * 10 + (s.p[i] - '0');
        }
        s.p += n;
        year = neg ? -year : year;
        expanded = true;
    }
    else
    {
        uint32_t y = 0;
        if (!s.digits(4, y))
        {
            return errc::malformed;
        }
        year = y;
    }
    if (year < k_min_year || year > k_max_year)
    {
        return errc::invalid_argument;
    }
    basic = !s.eat('-');
    if (basic && expanded)
    {
        return errc::malformed;
    }
    if (s.eat('W'))
    {
        uint32_t w = 0;
        uint32_t wd = 0;
        if (!s.digits(2, w) || (!basic && !s.eat('-')) || !s.digits(1, wd))
        {
            return errc::malformed;
        }
        const result<civil_date> d =
            from_iso_week(iso_week_date{year, static_cast<uint8_t>(w), static_cast<uint8_t>(wd)});
        if (!d)
        {
            return errc::invalid_argument;
        }
        out = d.value();
        return errc::ok;
    }
    const std::size_t run = s.digit_run();
    uint32_t a = 0;
    uint32_t b = 0;
    if (run == 3U)
    {
        if (!s.digits(3, a))
        {
            return errc::malformed;
        }
        const result<civil_date> d = from_ordinal(year, a);
        if (!d)
        {
            return errc::invalid_argument;
        }
        out = d.value();
        return errc::ok;
    }
    if (basic ? (run != 4U) : (run != 2U))
    {
        return errc::malformed;
    }
    if (!s.digits(2, a) || (!basic && !s.eat('-')) || !s.digits(2, b))
    {
        return errc::malformed;
    }
    out = civil_date{year, static_cast<uint8_t>(a), static_cast<uint8_t>(b)};
    return is_valid(out) ? errc::ok : errc::invalid_argument;
}

// ── formatting ──────────────────────────────────────────────────

struct writer
{
    std::array<char, k_max_formatted_length> buf{};
    std::size_t n{0};

    void put(char c) noexcept
    {
        if (n < buf.size())
        {
            buf[n] = c;
        }
        ++n;
    }
    void put_digits(uint64_t v, std::size_t width) noexcept
    {
        std::array<char, 20> tmp{};
        std::size_t k = 0;
        do
        {
            tmp[k++] = static_cast<char>('0' + v % 10U);
            v /= 10U;
        } while (v != 0U && k < tmp.size());
        while (k < width && k < tmp.size())
        {
            tmp[k++] = '0';
        }
        while (k > 0U)
        {
            put(tmp[--k]);
        }
    }
};

[[nodiscard]] uint8_t shortest_fraction_digits(uint32_t ns) noexcept
{
    if (ns == 0U)
    {
        return 0;
    }
    uint8_t d = 9;
    while (ns % 10U == 0U)
    {
        ns /= 10U;
        --d;
    }
    return d;
}

} // namespace

// ── public: RFC 3339 / RFC 9557 ─────────────────────────────────

result<date_time> parse_rfc3339(std::span<const char> text, const rfc3339_options& options) noexcept
{
    scanner s = make_scanner(text);
    date_time t{};
    const errc e = parse_rfc3339_prefix(s, options, t);
    if (e != errc::ok)
    {
        return e;
    }
    if (!s.done())
    {
        return errc::malformed;
    }
    return t;
}

const ixdtf_tag* ixdtf_suffix::find(std::span<const char> key) const noexcept
{
    const std::size_t n = tag_count < storage.size() ? tag_count : storage.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        if (same(storage[i].key, key))
        {
            return &storage[i];
        }
    }
    return nullptr;
}

result<date_time> parse_ixdtf(std::span<const char> text, ixdtf_suffix& suffix,
                              const ixdtf_options& options) noexcept
{
    suffix.time_zone = ixdtf_time_zone{};
    suffix.tag_count = 0;
    suffix.tags_dropped = 0;
    suffix.offset_inconsistent = false;

    scanner s = make_scanner(text);
    date_time t{};
    const errc e = parse_rfc3339_prefix(s, options.base, t);
    if (e != errc::ok)
    {
        return e;
    }
    const scanner suffix_start = s;

    // Pass 1: syntax, zone, per-tag rules, storage.
    std::size_t index = 0;
    std::size_t tags = 0;
    while (!s.done())
    {
        element el{};
        const errc ee = next_element(s, el);
        if (ee != errc::ok)
        {
            return ee;
        }
        if (!el.is_tag)
        {
            if (index != 0U)
            {
                return errc::malformed; // a time zone may only lead the suffix
            }
            ixdtf_time_zone& z = suffix.time_zone;
            z.present = true;
            z.critical = el.critical;
            z.name = el.key;
            if (el.key[0] == '+' || el.key[0] == '-')
            {
                errc range = errc::ok;
                if (!parse_zone_offset(el.key, z.offset_minutes, range))
                {
                    return errc::malformed;
                }
                if (range != errc::ok)
                {
                    return range;
                }
                z.is_offset = true;
                const bool inconsistent =
                    t.offset.kind == offset_kind::numeric && t.offset.minutes != z.offset_minutes;
                if (inconsistent && z.critical)
                {
                    return errc::rejected;
                }
                suffix.offset_inconsistent = inconsistent;
            }
            else
            {
                if (!valid_zone_name(el.key))
                {
                    return errc::malformed;
                }
                if (z.critical && (options.understands_zone == nullptr ||
                                   !options.understands_zone(options.context, el.key)))
                {
                    return errc::rejected;
                }
            }
        }
        else
        {
            if (++tags > k_max_ixdtf_tags)
            {
                return errc::rejected;
            }
            if (el.key[0] == '_' && !options.allow_experimental_keys)
            {
                return errc::rejected;
            }
            const ixdtf_tag tag{el.key, el.value, el.critical};
            if (el.critical && (options.understands_tag == nullptr ||
                                !options.understands_tag(options.context, tag)))
            {
                return errc::rejected;
            }
            if (suffix.tag_count < suffix.storage.size())
            {
                suffix.storage[suffix.tag_count++] = tag;
            }
            else if (el.critical)
            {
                return errc::no_resources; // a critical tag must reach the caller
            }
            else
            {
                ++suffix.tags_dropped;
            }
        }
        ++index;
    }

    // Pass 2: duplicate keys with differing values are inconsistent; critical ones are fatal.
    scanner a = suffix_start;
    while (tags > 1U && !a.done())
    {
        element ea{};
        if (next_element(a, ea) != errc::ok)
        {
            return errc::malformed;
        }
        scanner b = a;
        while (ea.is_tag && !b.done())
        {
            element eb{};
            if (next_element(b, eb) != errc::ok)
            {
                return errc::malformed;
            }
            if (eb.is_tag && same(ea.key, eb.key) && !same(ea.value, eb.value) &&
                (ea.critical || eb.critical))
            {
                return errc::rejected;
            }
        }
    }
    return t;
}

// ── public: ISO 8601 ────────────────────────────────────────────

result<civil_date> parse_iso8601_date(std::span<const char> text) noexcept
{
    scanner s = make_scanner(text);
    civil_date d{};
    bool basic = false;
    const errc e = parse_iso_date(s, d, basic);
    if (e != errc::ok)
    {
        return e;
    }
    if (!s.done())
    {
        return errc::malformed;
    }
    return d;
}

result<date_time> parse_iso8601(std::span<const char> text, const iso8601_options& options) noexcept
{
    scanner s = make_scanner(text);
    civil_date d{};
    bool basic = false;
    const errc de = parse_iso_date(s, d, basic);
    if (de != errc::ok)
    {
        return de;
    }
    if (!(s.eat('T') || s.eat('t') || (options.allow_space_separator && s.eat(' '))))
    {
        return errc::malformed;
    }
    date_time t{};
    uint32_t h = 0;
    uint32_t mi = 0;
    uint32_t se = 0;
    if (!s.digits(2, h) || (!basic && !s.eat(':')) || !s.digits(2, mi))
    {
        return errc::malformed;
    }
    const bool have_seconds = basic ? (s.digit_run() >= 2U) : s.eat(':');
    if (have_seconds)
    {
        if (!s.digits(2, se))
        {
            return errc::malformed;
        }
        const errc fe = parse_fraction(s, true, t);
        if (fe != errc::ok)
        {
            return fe;
        }
    }
    t.local.year = d.year;
    t.local.month = d.month;
    t.local.day = d.day;
    t.local.hour = static_cast<uint8_t>(h);
    t.local.minute = static_cast<uint8_t>(mi);
    t.local.second = static_cast<uint8_t>(se);

    if (s.eat('Z') || s.eat('z'))
    {
        t.offset = utc_offset{offset_kind::z, 0};
    }
    else if (s.peek('+') || s.peek('-'))
    {
        const bool neg = s.peek('-');
        ++s.p;
        uint32_t oh = 0;
        uint32_t om = 0;
        if (!s.digits(2, oh))
        {
            return errc::malformed;
        }
        if (!s.done())
        {
            if ((!basic && !s.eat(':')) || !s.digits(2, om))
            {
                return errc::malformed;
            }
        }
        const errc oe = check_offset_fields(oh, om);
        if (oe != errc::ok)
        {
            return oe;
        }
        set_numeric_offset(t.offset, neg, oh, om);
    }
    else
    {
        if (options.require_offset)
        {
            return errc::malformed;
        }
        t.offset = utc_offset{offset_kind::none, 0};
    }
    if (!s.done())
    {
        return errc::malformed;
    }
    const errc ve = validate(t);
    if (ve != errc::ok)
    {
        return ve;
    }
    return t;
}

// ── public: formatting ──────────────────────────────────────────

result<std::size_t> format_rfc3339(std::span<char> out, const date_time& t,
                                   const format_options& options) noexcept
{
    const civil_time& l = t.local;
    if (!is_valid(l, true) || options.fraction_digits < -1 || options.fraction_digits > 9 ||
        (t.offset.kind == offset_kind::numeric &&
         (t.offset.minutes <= -1440 || t.offset.minutes >= 1440)))
    {
        return errc::invalid_argument;
    }
    if (t.offset.kind == offset_kind::none && !options.allow_no_offset)
    {
        return errc::invalid_argument;
    }
    writer w;
    if (l.year >= 0 && l.year <= 9999)
    {
        w.put_digits(static_cast<uint64_t>(l.year), 4);
    }
    else if (options.expanded_year)
    {
        w.put(l.year < 0 ? '-' : '+');
        w.put_digits(l.year < 0 ? static_cast<uint64_t>(-l.year) : static_cast<uint64_t>(l.year),
                     6);
    }
    else
    {
        return errc::out_of_range;
    }
    w.put('-');
    w.put_digits(l.month, 2);
    w.put('-');
    w.put_digits(l.day, 2);
    w.put('T');
    w.put_digits(l.hour, 2);
    w.put(':');
    w.put_digits(l.minute, 2);
    w.put(':');
    w.put_digits(l.second, 2);
    const uint8_t digits = options.fraction_digits < 0
                               ? shortest_fraction_digits(l.nanosecond)
                               : static_cast<uint8_t>(options.fraction_digits);
    if (digits > 0U)
    {
        uint32_t frac = l.nanosecond;
        for (uint8_t i = digits; i < 9U; ++i)
        {
            frac /= 10U;
        }
        w.put('.');
        w.put_digits(frac, digits);
    }
    switch (t.offset.kind)
    {
        case offset_kind::none: break;
        case offset_kind::z: w.put('Z'); break;
        case offset_kind::minus_zero:
            w.put('-');
            w.put_digits(0, 2);
            w.put(':');
            w.put_digits(0, 2);
            break;
        case offset_kind::numeric:
        {
            const int32_t m = t.offset.minutes;
            const auto a = static_cast<uint32_t>(m < 0 ? -m : m);
            w.put(m < 0 ? '-' : '+');
            w.put_digits(a / 60U, 2);
            w.put(':');
            w.put_digits(a % 60U, 2);
            break;
        }
    }
    if (w.n > w.buf.size() || w.n > out.size())
    {
        return errc::no_resources;
    }
    std::memcpy(out.data(), w.buf.data(), w.n);
    return w.n;
}

// ── public: conversions ─────────────────────────────────────────

result<date_time> make_date_time(const posix_instant& t, utc_offset offset) noexcept
{
    if (offset.kind == offset_kind::none)
    {
        return errc::invalid_argument;
    }
    const result<civil_time> c = to_civil(t, offset.seconds());
    if (!c)
    {
        return c.error();
    }
    date_time d{};
    d.local = c.value();
    d.offset = offset;
    d.fraction_digits = shortest_fraction_digits(t.nanoseconds);
    return d;
}

result<date_time> make_date_time(const leap_table& table, const utc_instant& t,
                                 utc_offset offset) noexcept
{
    if (offset.kind == offset_kind::none)
    {
        return errc::invalid_argument;
    }
    const result<civil_time> c = table.to_civil(t, offset.seconds());
    if (!c)
    {
        return c.error();
    }
    date_time d{};
    d.local = c.value();
    d.offset = offset;
    d.fraction_digits = shortest_fraction_digits(t.nanoseconds);
    return d;
}

result<posix_instant> to_posix(const date_time& t, leap_mapping mapping) noexcept
{
    if (t.offset.kind == offset_kind::none)
    {
        return errc::invalid_state;
    }
    if (t.local.second != 60U)
    {
        return to_posix(t.local, t.offset.seconds());
    }
    const errc ve = validate(t);
    if (ve != errc::ok)
    {
        return ve;
    }
    civil_time before = t.local;
    before.second = 59;
    const result<posix_instant> p = to_posix(before, t.offset.seconds());
    if (!p)
    {
        return p.error();
    }
    switch (mapping)
    {
        case leap_mapping::clamp:
            return posix_instant{p.value().seconds, static_cast<uint32_t>(k_ns_per_s - 1)};
        case leap_mapping::repeat: return p;
        case leap_mapping::reject: break;
    }
    return errc::out_of_range;
}

result<utc_instant> to_utc(const leap_table& table, const date_time& t) noexcept
{
    if (t.offset.kind == offset_kind::none)
    {
        return errc::invalid_state;
    }
    const errc ve = validate(t);
    if (ve != errc::ok)
    {
        return ve;
    }
    return table.to_utc(t.local, t.offset.seconds());
}

} // namespace chronos::calendar
