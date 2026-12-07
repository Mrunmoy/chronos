// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/rfc3339.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

namespace chronos::calendar
{
namespace
{

std::span<const char> sv(std::string_view s)
{
    return {s.data(), s.size()};
}

std::string str(std::span<const char> s)
{
    return {s.data(), s.size()};
}

struct ixdtf_fixture : ::testing::Test
{
    std::array<ixdtf_tag, 4> storage{};
    ixdtf_suffix suffix{};
    ixdtf_options options{};

    void SetUp() override
    {
        suffix.storage = storage;
    }

    errc parse(std::string_view s)
    {
        return parse_ixdtf(sv(s), suffix, options).error();
    }
};

// ── RFC 9557 ────────────────────────────────────────────────────

TEST_F(ixdtf_fixture, rfc_examples_parse)
{
    EXPECT_EQ(parse("1996-12-19T16:39:57-08:00"), errc::ok);
    EXPECT_FALSE(suffix.time_zone.present);

    EXPECT_EQ(parse("1996-12-19T16:39:57-08:00[America/Los_Angeles]"), errc::ok);
    EXPECT_TRUE(suffix.time_zone.present);
    EXPECT_FALSE(suffix.time_zone.critical);
    EXPECT_EQ(str(suffix.time_zone.name), "America/Los_Angeles");

    EXPECT_EQ(parse("1996-12-19T16:39:57-08:00[America/Los_Angeles][u-ca=hebrew]"), errc::ok);
    ASSERT_EQ(suffix.tag_count, 1U);
    const ixdtf_tag* ca = suffix.find(sv("u-ca"));
    ASSERT_NE(ca, nullptr);
    EXPECT_EQ(str(ca->value), "hebrew");

    // Elective unknown tags are ignorable.
    EXPECT_EQ(parse("2022-07-08T00:14:07+01:00[knort=blargel]"), errc::ok);
    // Elective zone inconsistent with the offset: allowed (we cannot check names anyway).
    EXPECT_EQ(parse("2022-07-08T00:14:07+01:00[Europe/Paris]"), errc::ok);
}

TEST_F(ixdtf_fixture, critical_tags_need_understanding)
{
    EXPECT_EQ(parse("2022-07-08T00:14:07+01:00[!Europe/Paris]"), errc::rejected);
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[!knort=blargel]"), errc::rejected);
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[!u-ca=chinese][u-ca=japanese]"), errc::rejected);

    options.understands_tag = [](void*, const ixdtf_tag& t) noexcept
    { return std::string_view{t.key.data(), t.key.size()} == "u-ca"; };
    options.understands_zone = [](void* ctx, std::span<const char> n) noexcept
    { return *static_cast<std::string*>(ctx) == std::string{n.data(), n.size()}; };
    std::string known = "Europe/Paris";
    options.context = &known;
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[!Europe/Paris][!u-ca=gregory]"), errc::ok);
    EXPECT_TRUE(suffix.time_zone.critical);
    EXPECT_TRUE(suffix.storage[0].critical);
    // Understood keys still may not appear with conflicting values when critical.
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[u-ca=chinese][!u-ca=japanese]"), errc::rejected);
    // Elective duplicates: the first wins.
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[u-ca=chinese][u-ca=japanese]"), errc::ok);
    EXPECT_EQ(str(suffix.find(sv("u-ca"))->value), "chinese");
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[!knort=x]"), errc::rejected);
}

TEST_F(ixdtf_fixture, numeric_zone_consistency)
{
    EXPECT_EQ(parse("2022-07-08T00:14:07+01:00[!+01:00]"), errc::ok);
    EXPECT_TRUE(suffix.time_zone.is_offset);
    EXPECT_EQ(suffix.time_zone.offset_minutes, 60);
    EXPECT_EQ(parse("2022-07-08T00:14:07+01:00[!+02:00]"), errc::rejected);
    EXPECT_EQ(parse("2022-07-08T00:14:07+01:00[+02:00]"), errc::ok);
    EXPECT_TRUE(suffix.offset_inconsistent);
    // Z asserts no local offset, so it is never inconsistent (RFC 9557 section 3.4).
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[!+02:00]"), errc::ok);
    EXPECT_FALSE(suffix.offset_inconsistent);
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[+24:00]"), errc::invalid_argument);
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[+0200]"), errc::malformed);
}

TEST_F(ixdtf_fixture, experimental_keys)
{
    EXPECT_EQ(parse("1996-12-19T16:39:57-08:00[_foo=bar][_baz=bat]"), errc::rejected);
    options.allow_experimental_keys = true;
    EXPECT_EQ(parse("1996-12-19T16:39:57-08:00[_foo=bar][_baz=bat]"), errc::ok);
    EXPECT_EQ(suffix.tag_count, 2U);
}

TEST_F(ixdtf_fixture, syntax_errors)
{
    for (const char* s :
         {"2022-07-08T00:14:07Z[", "2022-07-08T00:14:07Z[]", "2022-07-08T00:14:07Z[!]",
          "2022-07-08T00:14:07Z[u-ca=]", "2022-07-08T00:14:07Z[U-CA=x]",
          "2022-07-08T00:14:07Z[a=b-]", "2022-07-08T00:14:07Z[a=b--c]",
          "2022-07-08T00:14:07Z[a=b c]", "2022-07-08T00:14:07Z[a=b]x",
          "2022-07-08T00:14:07Z[a=b][Europe/Paris]", "2022-07-08T00:14:07Z[.]",
          "2022-07-08T00:14:07Z[..]", "2022-07-08T00:14:07Z[Europe//Paris]",
          "2022-07-08T00:14:07Z[1abc]", "2022-07-08T00:14:07Z[a[b]", "2022-07-08T00:14:07Z[a=b=c]",
          "2022-07-08T00:14:07Z [a=b]"})
    {
        EXPECT_EQ(parse(s), errc::malformed) << s;
    }
    EXPECT_EQ(parse("2022-07-08T00:14:07Z[.a/_b.c-d+e]"), errc::ok);
}

TEST_F(ixdtf_fixture, storage_and_tag_bounds)
{
    std::string s = "2022-07-08T00:14:07Z";
    for (int i = 0; i < 6; ++i)
    {
        s += "[k" + std::to_string(i) + "=v]";
    }
    EXPECT_EQ(parse(s), errc::ok);
    EXPECT_EQ(suffix.tag_count, 4U);
    EXPECT_EQ(suffix.tags_dropped, 2U);
    // A critical tag that cannot be stored cannot reach the caller.
    options.understands_tag = [](void*, const ixdtf_tag&) noexcept { return true; };
    EXPECT_EQ(parse(s + "[!k9=v]"), errc::no_resources);
    std::string many = "2022-07-08T00:14:07Z";
    for (std::size_t i = 0; i <= k_max_ixdtf_tags; ++i)
    {
        many += "[a=b]";
    }
    EXPECT_EQ(parse(many), errc::rejected);
}

// ── ISO 8601 ────────────────────────────────────────────────────

errc iso_error(std::string_view s)
{
    return parse_iso8601(sv(s)).error();
}

civil_date iso_date(std::string_view s)
{
    return parse_iso8601_date(sv(s)).value();
}

TEST(iso8601, date_forms)
{
    EXPECT_EQ(iso_date("2024-03-01"), (civil_date{2024, 3, 1}));
    EXPECT_EQ(iso_date("20240301"), (civil_date{2024, 3, 1}));
    EXPECT_EQ(iso_date("2024-061"), (civil_date{2024, 3, 1}));
    EXPECT_EQ(iso_date("2024061"), (civil_date{2024, 3, 1}));
    EXPECT_EQ(iso_date("2024-W09-5"), (civil_date{2024, 3, 1}));
    EXPECT_EQ(iso_date("2024W095"), (civil_date{2024, 3, 1}));
    EXPECT_EQ(iso_date("2020-W53-7"), (civil_date{2021, 1, 3}));
    EXPECT_EQ(iso_date("+12345-01-01"), (civil_date{12345, 1, 1}));
    EXPECT_EQ(iso_date("-0001-12-31"), (civil_date{-1, 12, 31}));
    EXPECT_EQ(iso_date("+1000000000000-12-31"), (civil_date{1'000'000'000'000, 12, 31}));
    for (const char* bad :
         {"2024-03", "202403", "2024-3-01", "+2024-0301", "+20240301", "2024-W9-5", "2024-W095",
          "2024W09-5", "2024-0611", "20240301T", "+123-01-01", "+12345678901234-01-01", ""})
    {
        EXPECT_FALSE(parse_iso8601_date(sv(bad)).has_value()) << bad;
    }
    EXPECT_EQ(parse_iso8601_date(sv("2023-366")).error(), errc::invalid_argument);
    EXPECT_EQ(parse_iso8601_date(sv("2021-W53-1")).error(), errc::invalid_argument);
    EXPECT_EQ(parse_iso8601_date(sv("2024-W01-8")).error(), errc::invalid_argument);
}

TEST(iso8601, date_time_forms)
{
    const date_time a = parse_iso8601(sv("20240301T123456,5+0530")).value();
    EXPECT_EQ(a.local, (civil_time{2024, 3, 1, 12, 34, 56, 500'000'000}));
    EXPECT_EQ(a.offset, (utc_offset{offset_kind::numeric, 330}));
    const date_time b = parse_iso8601(sv("2024-03-01T12:34")).value();
    EXPECT_EQ(b.local, (civil_time{2024, 3, 1, 12, 34, 0, 0}));
    EXPECT_EQ(b.offset.kind, offset_kind::none);
    EXPECT_EQ(to_posix(b).error(), errc::invalid_state);
    EXPECT_EQ(parse_iso8601(sv("2024-03-01T12:34"), iso8601_options{false, true}).error(),
              errc::malformed);
    EXPECT_EQ(parse_iso8601(sv("2024-061T12:34:56-08")).value().offset.minutes, -480);
    EXPECT_EQ(parse_iso8601(sv("2024-W09-5T12:34:56.25Z")).value().local.nanosecond, 250'000'000U);
    EXPECT_EQ(parse_iso8601(sv("2024-03-01 12:34:56Z"), iso8601_options{true, false})
                  .value()
                  .local.second,
              56);
    EXPECT_EQ(parse_iso8601(sv("2016-12-31T23:59:60Z")).value().local.second, 60);
    EXPECT_EQ(parse_iso8601(sv("2024-03-01T12:34:56-00:00")).value().offset.kind,
              offset_kind::minus_zero);
    EXPECT_EQ(parse_iso8601(sv("+12345-03-01T12:34:56Z")).value().local.year, 12345);
    EXPECT_EQ(parse_iso8601(sv("20240301T1234Z")).value().local.minute, 34);
}

TEST(iso8601, rejects_mixed_and_unsupported_forms)
{
    EXPECT_EQ(iso_error("20240301T12:34:56Z"), errc::malformed); // basic date, extended time
    EXPECT_EQ(iso_error("2024-03-01T123456Z"), errc::malformed); // extended date, basic time
    EXPECT_EQ(iso_error("2024-03-01T12:34:56+0530"), errc::malformed);
    EXPECT_EQ(iso_error("20240301T123456+05:30"), errc::malformed);
    EXPECT_EQ(iso_error("2024-03-01T12:34.5"), errc::malformed); // fraction of a minute
    EXPECT_EQ(iso_error("2024-03-01T12"), errc::malformed);      // hour only
    EXPECT_EQ(iso_error("2024-03-01T24:00:00"), errc::invalid_argument);
    EXPECT_EQ(iso_error("2024-03-01"), errc::malformed); // date only: use parse_iso8601_date
    EXPECT_EQ(iso_error("2024-03-01T12:34:56Z "), errc::malformed);
    EXPECT_EQ(iso_error("2024-03-01T12:34:56+"), errc::malformed);
    EXPECT_EQ(iso_error("2024-03-01T12:34:56+05:3"), errc::malformed);
    EXPECT_EQ(iso_error("2016-12-31T22:59:60Z"), errc::invalid_argument);
}

} // namespace
} // namespace chronos::calendar
