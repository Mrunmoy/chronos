// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/calendar/default_leap_table.hpp"
#include "chronos/calendar/leap_file.hpp"
#include "chronos/calendar/sha1.hpp"

#include <gtest/gtest.h>

#include <array>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace chronos::calendar
{
namespace
{

std::string read_file(const char* name)
{
    std::ifstream in(std::string{CHRONOS_CALENDAR_TEST_DATA} + "/" + name, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

std::span<const char> view(const std::string& s)
{
    return {s.data(), s.size()};
}

std::string hex(const sha1::digest& d)
{
    static const char* k = "0123456789abcdef";
    std::string out;
    for (const uint8_t b : d)
    {
        out += k[b >> 4];
        out += k[b & 15];
    }
    return out;
}

std::string sha1_of(const std::string& s)
{
    sha1 h;
    h.update(std::span<const uint8_t>{reinterpret_cast<const uint8_t*>(s.data()), s.size()});
    return hex(h.finish());
}

TEST(sha1, fips_180_examples)
{
    EXPECT_EQ(sha1_of(""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    EXPECT_EQ(sha1_of("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
    EXPECT_EQ(sha1_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    sha1 h;
    for (int i = 0; i < 1'000'000; ++i)
    {
        h.update(uint8_t{'a'});
    }
    EXPECT_EQ(hex(h.finish()), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    // 55/56/63/64-byte inputs straddle the padding boundary.
    EXPECT_EQ(sha1_of(std::string(55, 'x')), "cef734ba81a024479e09eb5a75b6ddae62e6abf1");
    EXPECT_EQ(sha1_of(std::string(56, 'x')), "901305367c259952f4e7af8323f480d59f81335b");
    EXPECT_EQ(sha1_of(std::string(64, 'x')), "bb2fa3ee7afb9f54c6dfb5d021f14b1ffe40c163");
}

TEST(leap_file, parses_and_verifies_the_iana_file)
{
    const std::string file = read_file("leap-seconds.list");
    ASSERT_FALSE(file.empty());
    std::array<leap_entry, 64> storage{};
    const result<leap_file> r = parse_leap_seconds_list(view(file), storage);
    ASSERT_TRUE(r.has_value()) << static_cast<int>(r.error());
    EXPECT_TRUE(r.value().hash_present);
    EXPECT_TRUE(r.value().hash_verified);
    const leap_table& t = r.value().table;
    ASSERT_EQ(t.entries().size(), k_default_leap_entries.size());
    for (std::size_t i = 0; i < t.entries().size(); ++i)
    {
        EXPECT_EQ(t.entries()[i], k_default_leap_entries[i]);
    }
    EXPECT_EQ(t.expires(), k_default_leap_expires);
    EXPECT_EQ(t.updated(), k_default_leap_updated);
}

TEST(leap_file, crlf_line_endings_are_accepted)
{
    std::string file = read_file("leap-seconds.list");
    std::string crlf;
    for (const char c : file)
    {
        if (c == '\n')
        {
            crlf += '\r';
        }
        crlf += c;
    }
    std::array<leap_entry, 64> storage{};
    EXPECT_TRUE(parse_leap_seconds_list(view(crlf), storage).has_value());
}

TEST(leap_file, corruption_is_rejected_by_the_hash)
{
    std::string file = read_file("leap-seconds.list");
    // Move the 2017 leap second one day later: still structurally valid, only the hash
    // catches it.
    const std::size_t pos = file.find("3692217600");
    ASSERT_NE(pos, std::string::npos);
    file.replace(pos, 10, "3692304000");
    std::array<leap_entry, 64> storage{};
    EXPECT_EQ(parse_leap_seconds_list(view(file), storage).error(), errc::rejected);
    const result<leap_file> ignored =
        parse_leap_seconds_list(view(file), storage, leap_hash_policy::ignore);
    ASSERT_TRUE(ignored.has_value());
    EXPECT_FALSE(ignored.value().hash_verified);
    EXPECT_EQ(ignored.value().table.entries().back().effective, 3'692'304'000 - 2'208'988'800);
}

TEST(leap_file, truncation_and_missing_hash)
{
    const std::string file = read_file("leap-seconds.list");
    const std::string no_hash = file.substr(0, file.find("#h"));
    std::array<leap_entry, 64> storage{};
    EXPECT_EQ(parse_leap_seconds_list(view(no_hash), storage).error(), errc::rejected);
    const result<leap_file> r =
        parse_leap_seconds_list(view(no_hash), storage, leap_hash_policy::verify_if_present);
    ASSERT_TRUE(r.has_value());
    EXPECT_FALSE(r.value().hash_present);
    // Dropping the last data line changes the digest.
    const std::size_t last = file.find("3692217600");
    std::string truncated = file.substr(0, last) + file.substr(file.find('\n', last) + 1);
    EXPECT_EQ(parse_leap_seconds_list(view(truncated), storage).error(), errc::rejected);
}

TEST(leap_file, storage_bound_is_enforced)
{
    const std::string file = read_file("leap-seconds.list");
    std::array<leap_entry, 27> small{};
    EXPECT_EQ(parse_leap_seconds_list(view(file), small).error(), errc::no_resources);
    EXPECT_EQ(parse_leap_seconds_list(view(file), std::span<leap_entry>{}).error(),
              errc::no_resources);
}

TEST(leap_file, malformed_inputs)
{
    std::array<leap_entry, 8> s{};
    const auto parse = [&](const std::string& f)
    { return parse_leap_seconds_list(view(f), s, leap_hash_policy::ignore).error(); };
    const std::string head = "#$ 3992312697\n#@ 4023129600\n";
    EXPECT_EQ(parse(head + "2272060800 10 # 1 Jan 1972\n"), errc::ok);
    EXPECT_EQ(parse("#$ 3992312697\n2272060800 10\n"), errc::malformed);        // no expiry
    EXPECT_EQ(parse(head), errc::malformed);                                    // no entries
    EXPECT_EQ(parse(head + "#@ 4023129600\n2272060800 10\n"), errc::malformed); // duplicate
    EXPECT_EQ(parse(head + "2272060800\n"), errc::malformed);                   // one field
    EXPECT_EQ(parse(head + "2272060800 10 x\n"), errc::malformed);              // junk
    EXPECT_EQ(parse(head + "2272060800 -10\n"), errc::malformed);
    EXPECT_EQ(parse(head + "2272060801 10\n"), errc::malformed);                // not midnight
    EXPECT_EQ(parse(head + "2272060800 10\n2272060800 11\n"), errc::malformed); // not increasing
    EXPECT_EQ(parse(head + "1234567890123456789 10\n"), errc::malformed);       // too long
    EXPECT_EQ(parse(head + "2272060800 10\n#h 1 2 3 4\n"), errc::malformed);    // 4 words
    EXPECT_EQ(parse(head + "2272060800 10\n#h 1 2 3 4 5\n2287785600 11\n"),
              errc::malformed); // after hash
    EXPECT_EQ(parse(head + "2272060800 10\n#h 1 2 3 4 123456789\n"), errc::malformed);
    EXPECT_EQ(parse(head + "2272060800 10\n#h 1 2 3 4 5g\n"), errc::malformed);
    EXPECT_EQ(parse(std::string{}), errc::malformed);
}

} // namespace
} // namespace chronos::calendar
