// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/nmea.hpp"
#include "chronos/gnss/nmea_time.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <random>
#include <string>

namespace chronos::gnss
{
namespace
{

struct gpsd_excerpt
{
    const char* file;
    const char* text;
    errc expected;
};

#include "gpsd_nmea_excerpts.inc"

constexpr int64_t k_ns = 1'000'000'000;

std::span<const char> view(const std::string& s)
{
    return {s.data(), s.size()};
}

/// Wrap a body ("GPRMC,...") with '$', checksum and no terminator.
std::string make(const std::string& body)
{
    unsigned sum = 0;
    for (const char c : body)
    {
        sum ^= static_cast<unsigned char>(c);
    }
    char hex[4];
    std::snprintf(hex, sizeof hex, "%02X", sum);
    return "$" + body + "*" + hex;
}

monotonic_time at_ms(int64_t ms)
{
    return monotonic_time{nanoseconds{ms * 1'000'000}};
}

int64_t unix_s(const time_message& m)
{
    return m.utc.time_since_epoch().count() / k_ns;
}

TEST(nmea_parse, gpsd_excerpts_have_expected_outcome)
{
    for (const auto& e : k_gpsd_excerpts)
    {
        const auto r = nmea::parse({e.text, std::strlen(e.text)});
        EXPECT_EQ(r.has_value() ? errc::ok : r.error(), e.expected) << e.file << ": " << e.text;
    }
}

TEST(nmea_parse, rmc_fields)
{
    const char* t = "$GNRMC,014500.00,A,4404.1306024,N,12118.8446777,W,0.013,,231221,,,D,V*04";
    const auto r = nmea::parse({t, std::strlen(t)});
    ASSERT_TRUE(r.has_value());
    const auto& s = r.value();
    EXPECT_EQ(s.source, nmea::talker::gn);
    EXPECT_EQ(s.type, nmea::sentence_type::rmc);
    EXPECT_TRUE(s.rmc.has_time);
    EXPECT_EQ(s.rmc.time.hour, 1);
    EXPECT_EQ(s.rmc.time.minute, 45);
    EXPECT_EQ(s.rmc.time.second, 0);
    EXPECT_EQ(s.rmc.time.fraction_digits, 2);
    EXPECT_EQ(s.rmc.status, 'A');
    EXPECT_TRUE(s.rmc.has_date);
    EXPECT_EQ(s.rmc.day, 23);
    EXPECT_EQ(s.rmc.month, 12);
    EXPECT_EQ(s.rmc.year2, 21);
    EXPECT_EQ(s.rmc.mode, 'D');
    EXPECT_EQ(s.rmc.nav_status, 'V');
}

TEST(nmea_parse, zda_gga_gsa_fields)
{
    const char* z = "$GPZDA,160012.71,11,03,2004,-1,00*7D";
    const auto zr = nmea::parse({z, std::strlen(z)});
    ASSERT_TRUE(zr.has_value());
    EXPECT_EQ(zr.value().zda.year, 2004);
    EXPECT_EQ(zr.value().zda.time.nanosecond, 710'000'000U);
    EXPECT_TRUE(zr.value().zda.has_zone);
    EXPECT_EQ(zr.value().zda.zone_hours, -1);

    const char* g = "$GNGGA,074150.799,,,,,0,00,,,M,0.0,M,,0000,*64";
    const auto gr = nmea::parse({g, std::strlen(g)});
    ASSERT_TRUE(gr.has_value());
    EXPECT_EQ(gr.value().gga.quality, 0);
    EXPECT_EQ(gr.value().gga.time.nanosecond, 799'000'000U);

    const auto sa = nmea::parse(view(make("GNGSA,A,3,80,71,73,79,69,,,,,,,,1.83,1.09,1.47,1")));
    ASSERT_TRUE(sa.has_value());
    EXPECT_EQ(sa.value().gsa.fix_mode, 3);
    EXPECT_TRUE(sa.value().gsa.has_system_id);
    EXPECT_EQ(sa.value().gsa.system_id, 1);
}

TEST(nmea_parse, structural_errors)
{
    EXPECT_EQ(nmea::parse(view(std::string("$GPRMC,,V,,,,,,,,,,N*54"))).error(), errc::rejected);
    EXPECT_EQ(nmea::parse(view(std::string("$GPRMC,,V,,,,,,,,,,N*5"))).error(), errc::malformed);
    EXPECT_EQ(nmea::parse(view(std::string("$GPRMC,,V,,,,,,,,,,N"))).error(), errc::malformed);
    EXPECT_EQ(nmea::parse(view(std::string("GPRMC,,V,,,,,,,,,,N*53"))).error(), errc::malformed);
    EXPECT_EQ(nmea::parse(view(std::string("$GPRMC,,V,,,,,,,,,,N*G3"))).error(),
              errc::malformed);
    EXPECT_EQ(nmea::parse(std::span<const char>{}).error(), errc::malformed);
    // Lower-case checksum accepted.
    EXPECT_TRUE(nmea::parse(view(std::string("$GPZDA,160012.71,11,03,2004,-1,00*7d"))));
    // Unsupported talker / type, but valid frame.
    EXPECT_EQ(nmea::parse(view(make("PUBX,00"))).error(), errc::not_supported);
    EXPECT_EQ(nmea::parse(view(make("GPGSV,1,1,00"))).error(), errc::not_supported);
    EXPECT_EQ(nmea::parse(view(make("GPrmc,,V,,,,,,,,,,N"))).error(), errc::malformed);
    // Length: 80 chars of text max.
    std::string body = "GPGGA,123519.123456789,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,";
    while (make(body).size() < nmea::k_max_text)
    {
        body.insert(16, "0");
    }
    EXPECT_EQ(make(body).size(), nmea::k_max_text);
    EXPECT_EQ(nmea::parse(view(make(body + "0"))).error(), errc::malformed);
}

TEST(nmea_parse, field_syntax_is_strict)
{
    const std::string good = "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W";
    ASSERT_TRUE(nmea::parse(view(make(good))));
    const char* bad[] = {
        "GPRMC,123519,X,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W",  // status
        "GPRMC,243519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W",  // hour
        "GPRMC,126019,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W",  // minute
        "GPRMC,123561,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W",  // second
        "GPRMC,123519.,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W", // empty fraction
        "GPRMC,123519.1234567890,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W",
        "GPRMC,12351,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W",   // short time
        "GPRMC,123519,A,48O7.038,N,01131.000,E,022.4,084.4,230394,003.1,W",  // letter O
        "GPRMC,123519,A,4807.038,,01131.000,E,022.4,084.4,230394,003.1,W",   // missing hemi
        "GPRMC,123519,A,4807.038,N,01131.000,Q,022.4,084.4,230394,003.1,W",  // bad hemi
        "GPRMC,123519,A,4807.038,N,01131.000,E,-022.4,084.4,230394,003.1,W", // signed speed
        "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,320394,003.1,W",  // day 32
        "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,231394,003.1,W",  // month 13
        "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,23039,003.1,W",   // short date
        "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W,Z", // mode
        "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1",    // too few
        "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W,A,V,X", // too many
        "GPZDA,160012.71,31,02,2004,-1,00",                                   // Feb 31
        "GPZDA,160012.71,11,03,04,-1,00",                                     // 2-digit year
        "GPZDA,160012.71,11,03,2004,-14,00",                                  // zone
        "GPZDA,160012.71,11,03,2004,-1,",                                     // half zone
        "GPZDA,160012.71,,03,2004,,",                                         // half date
        "GPGGA,123519,4807.038,N,01131.000,E,9,08,0.9,545.4,M,46.9,M,,",      // quality 9
        "GPGGA,123519,4807.038,N,01131.000,E,1,108,0.9,545.4,M,46.9,M,,",     // sats
        "GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,F,46.9,M,,",      // unit
        "GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,2000",  // station id
        "GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,,x",    // extra field
        "GPGSA,A,4,,,,,,,,,,,,,,,",                                           // mode 4
        "GPGSA,X,3,,,,,,,,,,,,,,,",                                           // selection
        "GPGSA,A,3,1234,,,,,,,,,,,,,,",                                       // PRN
        "GPGSA,A,3,,,,,,,,,,,,,,,,G",                                         // system id
        "GPGSA,A,3,,,,,,,,,,,,,,",                                            // too few
        "GPGSA,A,3,,,,,,,,,,,,,,1.0.0,",                                      // two dots
        "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W,,,,,,,,,,,,,,,,",
    };
    for (const char* b : bad)
    {
        const auto r = nmea::parse(view(make(b)));
        EXPECT_FALSE(r.has_value()) << b;
        if (!r.has_value())
        {
            EXPECT_EQ(r.error(), errc::malformed) << b;
        }
    }
    EXPECT_TRUE(nmea::parse(view(make("GPGSA,A,3,,,,,,,,,,,,,,,"))));
    EXPECT_TRUE(nmea::parse(view(make("GPZDA,235960,31,12,2016,,"))));
}

// ── framer ──────────────────────────────────────────────────────

nmea::framer::event feed(nmea::framer& f, const std::string& bytes, int64_t ms,
                         int* sentences = nullptr)
{
    nmea::framer::event last = nmea::framer::event::none;
    for (const char c : bytes)
    {
        const auto e = f.push(c, at_ms(ms));
        if (e != nmea::framer::event::none)
        {
            last = e;
        }
        if (e == nmea::framer::event::sentence && sentences != nullptr)
        {
            ++*sentences;
        }
    }
    return last;
}

TEST(nmea_framer, frames_crlf_and_lf_and_keeps_start_time)
{
    nmea::framer f;
    const std::string s = "$GPZDA,160012.71,11,03,2004,-1,00*7D";
    EXPECT_EQ(feed(f, "noise", 1), nmea::framer::event::none);
    EXPECT_EQ(f.stats().noise_bytes, 5U);
    EXPECT_EQ(f.push('$', at_ms(10)), nmea::framer::event::none);
    EXPECT_EQ(feed(f, s.substr(1) + "\r", 20), nmea::framer::event::none);
    EXPECT_EQ(f.push('\n', at_ms(30)), nmea::framer::event::sentence);
    EXPECT_EQ(std::string(f.sentence_text().data(), f.sentence_text().size()), s);
    EXPECT_EQ(f.sentence_received(), at_ms(10));
    EXPECT_TRUE(nmea::parse(f.sentence_text()));
    EXPECT_EQ(feed(f, s + "\n", 40), nmea::framer::event::sentence);
    EXPECT_EQ(f.stats().sentences, 2U);
}

TEST(nmea_framer, rejects_overlong_bad_bytes_and_restarts_on_dollar)
{
    nmea::framer f;
    EXPECT_EQ(feed(f, "$" + std::string(80, 'A'), 1), nmea::framer::event::overflow);
    EXPECT_EQ(feed(f, "AAAA\r\n", 1), nmea::framer::event::none); // discarded until '$'
    EXPECT_EQ(feed(f, "$GPZ\x01", 1), nmea::framer::event::bad_byte);
    EXPECT_EQ(feed(f, "$GPZDA,1$", 1), nmea::framer::event::aborted);
    int n = 0;
    EXPECT_EQ(feed(f, "GPZDA,160012.71,11,03,2004,-1,00*7D\r\n", 2, &n),
              nmea::framer::event::sentence);
    EXPECT_EQ(n, 1);
    EXPECT_EQ(feed(f, "$GP\rX", 1), nmea::framer::event::bad_terminator);
    EXPECT_EQ(f.stats().overflows, 1U);
    EXPECT_EQ(f.stats().bad_bytes, 1U);
    EXPECT_EQ(f.stats().aborted, 1U);
    EXPECT_EQ(f.stats().bad_terminators, 1U);
    // Exactly 82 bytes with CR LF is accepted.
    const std::string max80 = "$" + std::string(79, 'A');
    EXPECT_EQ(feed(f, max80 + "\r\n", 1), nmea::framer::event::sentence);
    EXPECT_EQ(f.sentence_text().size(), 80U);
}

TEST(nmea_framer, random_bytes_never_overrun)
{
    std::mt19937 rng(0x6E55);
    nmea::framer f;
    nmea_time_source src;
    for (int i = 0; i < 200'000; ++i)
    {
        const char* special = "$*,\r\n";
        const char c = (rng() % 4 == 0) ? special[rng() % 5] : static_cast<char>(rng() & 0xFFU);
        (void)f.push(c, at_ms(i));
        ASSERT_LE(f.sentence_text().size(), nmea::k_max_text);
        if (!f.sentence_text().empty())
        {
            (void)nmea::parse(f.sentence_text());
        }
        (void)src.push(c, at_ms(i)).has_value();
    }
}

// ── nmea_time_source ────────────────────────────────────────────

result<time_message> push_line(nmea_time_source& s, const std::string& text, int64_t ms)
{
    result<time_message> last = errc::unavailable;
    for (const char c : text + "\r\n")
    {
        const auto r = s.push(c, at_ms(ms));
        if (r.has_value())
        {
            last = r;
        }
    }
    return last;
}

TEST(nmea_time, rmc_label_with_century_pivot)
{
    nmea_time_source s;
    const auto m = push_line(
        s, "$GNRMC,000942.00,A,4404.13401,N,12118.85633,W,0.041,,100117,,,A*73", 500);
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(unix_s(m.value()), 1'484'006'982); // 2017-01-10T00:09:42Z
    EXPECT_EQ(m.value().validity, fix_validity::valid);
    EXPECT_EQ(m.value().received, at_ms(500));
    EXPECT_EQ(m.value().origin, message_origin::nmea_rmc);
    EXPECT_FALSE(m.value().gps_utc_valid);
    EXPECT_EQ(m.value().leap, leap_indicator::unknown);

    // The Telit HE910 after the 2019 rollover reported year 99: with pivot 1980 that is 1999
    // (the receiver is wrong; Chronos reports what it says, consistency checks must catch it).
    const auto bad = push_line(
        s, "$GPRMC,000231.42,A,4829.0005,N,00022.0016,E,0.16,212.28,220899,,,A*59", 600);
    EXPECT_FALSE(bad.has_value()); // .42 is not on a whole second
    const auto old = push_line(s, make("GPRMC,000231.00,A,4829.0005,N,00022.0016,E,0.16,212.28,220899,,,A"), 600);
    ASSERT_TRUE(old.has_value());
    EXPECT_EQ(unix_s(old.value()), 935'280'151); // 1999-08-22T00:02:31Z

    nmea_time_config c;
    c.century_pivot_year = 2000;
    nmea_time_source s2(c);
    const auto m2 = push_line(s2, make("GPRMC,000231.00,A,,,,,,,220899,,,A"), 0);
    ASSERT_TRUE(m2.has_value());
    EXPECT_EQ(unix_s(m2.value()), 935'280'151 + 3'155'760'000LL - 0); // 2099-08-22
}

TEST(nmea_time, rmc_validity_from_status_and_mode)
{
    nmea_time_source s;
    EXPECT_EQ(push_line(s, make("GPRMC,120000,V,,,,,,,010120,,"), 0).value().validity,
              fix_validity::invalid);
    EXPECT_EQ(push_line(s, make("GPRMC,120001,A,,,,,,,010120,,,N"), 0).value().validity,
              fix_validity::invalid);
    EXPECT_EQ(push_line(s, make("GPRMC,120002,A,,,,,,,010120,,,E"), 0).value().validity,
              fix_validity::invalid);
    EXPECT_EQ(push_line(s, make("GPRMC,120003,A,,,,,,,010120,,,R"), 0).value().validity,
              fix_validity::valid);
    EXPECT_EQ(push_line(s, make("GPRMC,120004,V,,,,,,,010120,,,A"), 0).value().validity,
              fix_validity::invalid);
    // No time or no date -> no label.
    EXPECT_FALSE(push_line(s, "$GPRMC,,V,,,,,,,,,,N*53", 0).has_value());
    // GSA "no fix" vetoes a following RMC within the status age.
    EXPECT_FALSE(push_line(s, make("GPGSA,A,1,,,,,,,,,,,,,,,"), 1000).has_value());
    EXPECT_EQ(push_line(s, make("GPRMC,120005,A,,,,,,,010120,,,A"), 1200).value().validity,
              fix_validity::invalid);
    EXPECT_EQ(push_line(s, make("GPRMC,120009,A,,,,,,,010120,,,A"), 5000).value().validity,
              fix_validity::valid);
}

TEST(nmea_time, zda_validity_correlates_with_same_second_gga)
{
    nmea_time_config c;
    c.carrier = nmea::sentence_type::zda;
    nmea_time_source s(c);
    // No status yet -> unknown.
    auto m = push_line(s, "$GNZDA,213712.000,12,02,2026,,*4B", 100);
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m.value().validity, fix_validity::unknown);
    EXPECT_EQ(unix_s(m.value()), 1'770'932'232); // 2026-02-12T21:37:12Z
    EXPECT_EQ(m.value().origin, message_origin::nmea_zda);
    // GGA for the same second with fix -> valid.
    EXPECT_FALSE(push_line(s, make("GNGGA,213713.00,,,,,1,05,,,M,,M,,"), 1100).has_value());
    EXPECT_EQ(push_line(s, "$GNZDA,213713.000,12,02,2026,,*4A", 1110).value().validity,
              fix_validity::valid);
    // GGA for another second does not correlate.
    EXPECT_FALSE(push_line(s, make("GNGGA,213713.00,,,,,0,00,,,M,,M,,"), 2100).has_value());
    EXPECT_EQ(push_line(s, "$GNZDA,213714.000,12,02,2026,,*4D", 2110).value().validity,
              fix_validity::unknown);
    // GGA no-fix for the same second -> invalid.
    EXPECT_FALSE(push_line(s, make("GNGGA,213715.00,,,,,0,00,,,M,,M,,"), 3100).has_value());
    EXPECT_EQ(push_line(s, "$GNZDA,213715.000,12,02,2026,,*4C", 3110).value().validity,
              fix_validity::invalid);
    // Stale status (beyond status_max_age) does not correlate.
    EXPECT_FALSE(push_line(s, make("GNGGA,213716.00,,,,,1,05,,,M,,M,,"), 4000).has_value());
    EXPECT_EQ(push_line(s, "$GNZDA,213716.000,12,02,2026,,*4F", 6000).value().validity,
              fix_validity::unknown);
    // RMC is not the carrier here.
    EXPECT_FALSE(push_line(s, make("GPRMC,120003,A,,,,,,,010120,,,R"), 0).has_value());
}

TEST(nmea_time, fraction_and_leap_second_labels)
{
    nmea_time_config c;
    c.carrier = nmea::sentence_type::zda;
    nmea_time_source s(c);
    // 23:59:60 is accepted as a leap-second label (POSIX of 23:59:59).
    auto m = push_line(s, make("GPZDA,235960.00,31,12,2016,,"), 0);
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(m.value().leap_second_label);
    EXPECT_EQ(unix_s(m.value()), 1'483'228'799);
    // :60 outside 23:59 is rejected.
    EXPECT_FALSE(push_line(s, make("GPZDA,125960.00,31,12,2016,,"), 0).has_value());
    // Fraction just below a whole second rounds up; mid-second labels are rejected.
    m = push_line(s, make("GPZDA,235958.9995,31,12,2016,,"), 0);
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(unix_s(m.value()), 1'483'228'799);
    EXPECT_FALSE(push_line(s, make("GPZDA,235958.200,31,12,2016,,"), 0).has_value());
    EXPECT_EQ(s.stats().rejected_labels, 2U);
}

TEST(nmea_time, labels_outside_the_realtime_range_are_rejected)
{
    // Regression (fuzzer): a ZDA year of 0622 overflowed the int64 nanosecond conversion.
    nmea_time_config c;
    c.carrier = nmea::sentence_type::zda;
    nmea_time_source s(c);
    EXPECT_FALSE(push_line(s, make("GNZDA,213712.000,12,02,0622,,"), 0).has_value());
    EXPECT_FALSE(push_line(s, make("GNZDA,213712.000,12,02,1969,,"), 0).has_value());
    EXPECT_FALSE(push_line(s, make("GNZDA,000000.000,12,04,2262,,"), 0).has_value());
    EXPECT_FALSE(push_line(s, make("GNZDA,000000.000,01,01,9999,,"), 0).has_value());
    EXPECT_TRUE(push_line(s, make("GNZDA,000000.000,01,01,1970,,"), 0).has_value());
    EXPECT_TRUE(push_line(s, make("GNZDA,000000.000,01,01,2262,,"), 0).has_value());
    EXPECT_EQ(s.stats().rejected_labels, 4U);
}

TEST(nmea_time, counts_errors)
{
    nmea_time_source s;
    (void)push_line(s, "$GPRMC,,V,,,,,,,,,,N*54", 0);
    (void)push_line(s, make("PUBX,00"), 0);
    (void)push_line(s, make("GPRMC,1"), 0);
    EXPECT_EQ(s.stats().checksum_errors, 1U);
    EXPECT_EQ(s.stats().unsupported, 1U);
    EXPECT_EQ(s.stats().malformed, 1U);
}

} // namespace
} // namespace chronos::gnss
