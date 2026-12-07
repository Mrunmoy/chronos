// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/default_leap_table.hpp"
#include "chronos/calendar/rfc3339.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <string>
#include <string_view>

namespace chronos::calendar
{
namespace
{

#include "calendar_vectors.inc"

std::span<const char> sv(std::string_view s)
{
    return {s.data(), s.size()};
}

std::string fmt(const date_time& t, const format_options& o = {})
{
    std::array<char, k_max_formatted_length> buf{};
    const result<std::size_t> n = format_rfc3339(buf, t, o);
    return n ? std::string{buf.data(), n.value()} : std::string{"<error>"};
}

errc parse_error(std::string_view s)
{
    return parse_rfc3339(sv(s)).error();
}

// ── RFC 3339 ────────────────────────────────────────────────────

TEST(rfc3339, rfc_section_5_8_examples)
{
    const date_time a = parse_rfc3339(sv("1985-04-12T23:20:50.52Z")).value();
    EXPECT_EQ(a.local, (civil_time{1985, 4, 12, 23, 20, 50, 520'000'000}));
    EXPECT_EQ(a.offset.kind, offset_kind::z);
    EXPECT_EQ(a.fraction_digits, 2);
    EXPECT_EQ(fmt(a), "1985-04-12T23:20:50.52Z");

    const date_time b = parse_rfc3339(sv("1996-12-19T16:39:57-08:00")).value();
    EXPECT_EQ(b.offset, (utc_offset{offset_kind::numeric, -480}));
    EXPECT_EQ(to_posix(b).value().seconds,
              to_posix(parse_rfc3339(sv("1996-12-20T00:39:57Z")).value()).value().seconds);

    const date_time c = parse_rfc3339(sv("1990-12-31T23:59:60Z")).value();
    const date_time d = parse_rfc3339(sv("1990-12-31T15:59:60-08:00")).value();
    const leap_table t = default_leap_table();
    EXPECT_EQ(to_utc(t, c).value(), to_utc(t, d).value());

    const date_time e = parse_rfc3339(sv("1937-01-01T12:00:27.87+00:20")).value();
    EXPECT_EQ(e.offset.minutes, 20);
    EXPECT_EQ(fmt(e), "1937-01-01T12:00:27.87+00:20");
}

TEST(rfc3339, offset_spellings_are_distinct)
{
    EXPECT_EQ(parse_rfc3339(sv("2024-01-01T00:00:00Z")).value().offset.kind, offset_kind::z);
    EXPECT_EQ(parse_rfc3339(sv("2024-01-01T00:00:00z")).value().offset.kind, offset_kind::z);
    const utc_offset mz = parse_rfc3339(sv("2024-01-01T00:00:00-00:00")).value().offset;
    EXPECT_EQ(mz.kind, offset_kind::minus_zero);
    EXPECT_FALSE(mz.local_offset_known());
    const utc_offset pz = parse_rfc3339(sv("2024-01-01T00:00:00+00:00")).value().offset;
    EXPECT_EQ(pz, (utc_offset{offset_kind::numeric, 0}));
    EXPECT_TRUE(pz.local_offset_known());
    for (const char* s :
         {"2024-01-01T00:00:00Z", "2024-01-01T00:00:00-00:00", "2024-01-01T00:00:00+00:00"})
    {
        EXPECT_EQ(fmt(parse_rfc3339(sv(s)).value()), s);
    }
}

TEST(rfc3339, strictness)
{
    EXPECT_EQ(parse_error("2024-01-01T00:00:00"), errc::malformed);  // offset required
    EXPECT_EQ(parse_error("2024-01-01 00:00:00Z"), errc::malformed); // space not enabled
    EXPECT_TRUE(parse_rfc3339(sv("2024-01-01 00:00:00Z"), rfc3339_options{true, true}).has_value());
    EXPECT_EQ(parse_rfc3339(sv("2024-01-01t00:00:00Z"), rfc3339_options{false, false}).error(),
              errc::malformed);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00.Z"), errc::malformed);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00,5Z"), errc::malformed);
    EXPECT_EQ(parse_error("24-01-01T00:00:00Z"), errc::malformed);
    EXPECT_EQ(parse_error("+2024-01-01T00:00:00Z"), errc::malformed);
    EXPECT_EQ(parse_error("2024-1-01T00:00:00Z"), errc::malformed);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00+0100"), errc::malformed);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00+01"), errc::malformed);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00Z "), errc::malformed);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00ZZ"), errc::malformed);
    EXPECT_EQ(parse_error(""), errc::malformed);
    EXPECT_EQ(parse_error("2024-01-01T00:00:0"), errc::malformed);
    EXPECT_EQ(parse_error("2024-13-01T00:00:00Z"), errc::invalid_argument);
    EXPECT_EQ(parse_error("2023-02-29T00:00:00Z"), errc::invalid_argument);
    EXPECT_EQ(parse_error("2024-01-01T24:00:00Z"), errc::invalid_argument);
    EXPECT_EQ(parse_error("2024-01-01T00:60:00Z"), errc::invalid_argument);
    EXPECT_EQ(parse_error("2024-01-01T00:00:61Z"), errc::invalid_argument);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00+24:00"), errc::invalid_argument);
    EXPECT_EQ(parse_error("2024-01-01T00:00:00+01:60"), errc::invalid_argument);
    EXPECT_TRUE(parse_rfc3339(sv("2024-02-29T00:00:00Z")).has_value());
    EXPECT_TRUE(parse_rfc3339(sv("0000-01-01T00:00:00Z")).has_value());
    EXPECT_TRUE(parse_rfc3339(sv("9999-12-31T23:59:59.999999999+23:59")).has_value());
}

TEST(rfc3339, leap_second_placement)
{
    // :60 is only valid at UTC 23:59 (shifted by the offset).
    EXPECT_TRUE(parse_rfc3339(sv("2016-12-31T23:59:60Z")).has_value());
    EXPECT_TRUE(parse_rfc3339(sv("2017-01-01T05:29:60+05:30")).has_value());
    EXPECT_TRUE(parse_rfc3339(sv("2016-12-31T23:59:60-00:00")).has_value());
    EXPECT_EQ(parse_error("2016-12-31T23:58:60Z"), errc::invalid_argument);
    EXPECT_EQ(parse_error("2016-12-31T23:59:60+01:00"), errc::invalid_argument);
    // Structurally fine, but there was no leap second at the end of 2018.
    const date_time no_leap = parse_rfc3339(sv("2018-12-31T23:59:60Z")).value();
    EXPECT_EQ(to_utc(default_leap_table(), no_leap).error(), errc::out_of_range);
    // Beyond the table's expiry the answer is unknown.
    const date_time future = parse_rfc3339(sv("2030-06-30T23:59:60Z")).value();
    EXPECT_EQ(to_utc(default_leap_table(), future).error(), errc::stale);
    EXPECT_EQ(to_utc(leap_table{}, future).error(), errc::unsynchronised);
    // Without a table the caller chooses how to map it.
    const date_time leap = parse_rfc3339(sv("2016-12-31T23:59:60.25Z")).value();
    EXPECT_EQ(to_posix(leap, leap_mapping::clamp).value(),
              (posix_instant{1'483'228'799, 999'999'999}));
    EXPECT_EQ(to_posix(leap, leap_mapping::repeat).value(),
              (posix_instant{1'483'228'799, 250'000'000}));
    EXPECT_EQ(to_posix(leap, leap_mapping::reject).error(), errc::out_of_range);
}

TEST(rfc3339, fractions)
{
    const date_time a = parse_rfc3339(sv("2024-01-01T00:00:00.123456789123Z")).value();
    EXPECT_EQ(a.local.nanosecond, 123'456'789U);
    EXPECT_TRUE(a.fraction_truncated);
    EXPECT_EQ(a.fraction_digits, 9);
    const std::string long_frac = "2024-01-01T00:00:00." + std::string(10'000, '9') + "Z";
    EXPECT_EQ(parse_rfc3339(sv(long_frac)).value().local.nanosecond, 999'999'999U);
    date_time t = a;
    EXPECT_EQ(fmt(t, format_options{3, false, false}), "2024-01-01T00:00:00.123Z");
    EXPECT_EQ(fmt(t, format_options{0, false, false}), "2024-01-01T00:00:00Z");
    EXPECT_EQ(fmt(t, format_options{9, false, false}), "2024-01-01T00:00:00.123456789Z");
    t.local.nanosecond = 500'000'000;
    EXPECT_EQ(fmt(t), "2024-01-01T00:00:00.5Z");
    EXPECT_EQ(fmt(t, format_options{6, false, false}), "2024-01-01T00:00:00.500000Z");
}

TEST(rfc3339, formatting_bounds)
{
    const date_time t = parse_rfc3339(sv("2024-06-30T12:34:56.789-07:00")).value();
    std::array<char, 64> buf{};
    const std::size_t n = format_rfc3339(buf, t).value();
    EXPECT_EQ(n, std::strlen("2024-06-30T12:34:56.789-07:00"));
    for (std::size_t cap = 0; cap < n; ++cap)
    {
        std::array<char, 64> small{};
        EXPECT_EQ(format_rfc3339(std::span<char>{small.data(), cap}, t).error(),
                  errc::no_resources);
        EXPECT_EQ(small[cap], '\0'); // nothing written past the capacity
    }
    date_time big = t;
    big.local.year = 10'000;
    EXPECT_EQ(format_rfc3339(buf, big).error(), errc::out_of_range);
    EXPECT_EQ(fmt(big, format_options{-1, true, false}), "+010000-06-30T12:34:56.789-07:00");
    big.local.year = -k_max_year;
    big.local.month = 1;
    big.local.day = 1;
    big.local.second = 60;
    big.local.hour = 23;
    big.local.minute = 59;
    big.local.nanosecond = 999'999'999;
    big.offset = utc_offset{offset_kind::numeric, -1439};
    const std::string longest = fmt(big, format_options{9, true, false});
    EXPECT_EQ(longest, "-1000000000000-01-01T23:59:60.999999999-23:59");
    EXPECT_LE(longest.size(), k_max_formatted_length);
    date_time local = t;
    local.offset.kind = offset_kind::none;
    EXPECT_EQ(format_rfc3339(buf, local).error(), errc::invalid_argument);
    EXPECT_EQ(fmt(local, format_options{-1, false, true}), "2024-06-30T12:34:56.789");
    EXPECT_EQ(format_rfc3339(buf, t, format_options{10, false, false}).error(),
              errc::invalid_argument);
}

TEST(rfc3339, matches_independent_reference_vectors)
{
    for (const rfc3339_vector& v : k_rfc3339_vectors)
    {
        const posix_instant p{v.seconds, v.nanoseconds};
        const utc_offset off = v.offset_minutes == 0
                                   ? utc_offset{offset_kind::z, 0}
                                   : utc_offset{offset_kind::numeric, v.offset_minutes};
        const date_time dt = make_date_time(p, off).value();
        EXPECT_EQ(fmt(dt), v.text);
        const date_time back = parse_rfc3339(sv(v.text)).value();
        EXPECT_EQ(to_posix(back).value(), p) << v.text;
    }
}

TEST(rfc3339, make_date_time_names_leap_second)
{
    const leap_table t = default_leap_table();
    const utc_instant u = t.to_utc(civil_time{2015, 6, 30, 23, 59, 60, 0}).value();
    const date_time dt =
        make_date_time(t, utc_instant{u.seconds, 5'000'000}, utc_offset{offset_kind::numeric, 120})
            .value();
    EXPECT_EQ(fmt(dt), "2015-07-01T01:59:60.005+02:00");
    EXPECT_EQ(make_date_time(posix_instant{}, utc_offset{offset_kind::none, 0}).error(),
              errc::invalid_argument);
}

} // namespace
} // namespace chronos::calendar
