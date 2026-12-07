// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/rtc/persistent_state.hpp"
#include "chronos/rtc/ram_storage.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstring>

namespace chronos::rtc
{
namespace
{

persistent_state sample() noexcept
{
    persistent_state s{};
    s.last_known_good_valid = true;
    s.last_known_good = calendar::posix_instant{1'800'000'000, 123'456'789};
    s.last_known_good_uncertainty = std::chrono::milliseconds{3};
    s.rtc_set_valid = true;
    s.rtc_last_set = calendar::posix_instant{1'799'990'000, 0};
    s.rtc_set_uncertainty = std::chrono::milliseconds{20};
    s.rtc_calibration_valid = true;
    s.rtc_frequency = frequency_offset::from_ppb(-12'345);
    s.rtc_frequency_uncertainty = frequency_offset::from_ppb(500);
    s.clock_calibration_valid = true;
    s.clock_frequency = frequency_offset{int64_t{-3} * 65536 - 7};
    s.clock_frequency_uncertainty = frequency_offset::from_ppb(20);
    s.temperature_valid = true;
    s.temperature_centi_c = -1050;
    s.tai_offset_valid = true;
    s.tai_minus_utc_s = 37;
    return s;
}

TEST(persistent_state, crc32_check_value)
{
    const char* digits = "123456789";
    EXPECT_EQ(crc32(std::as_bytes(std::span<const char>{digits, 9})), 0xCBF4'3926U);
    EXPECT_EQ(crc32({}), 0U);
}

TEST(persistent_state, round_trip_and_fixed_layout)
{
    const persistent_state s = sample();
    const record_bytes raw = encode(s, 42).value();
    EXPECT_EQ(raw[0], std::byte{'C'});
    EXPECT_EQ(raw[3], std::byte{'S'});
    EXPECT_EQ(std::to_integer<int>(raw[4]), 1); // version, little-endian
    EXPECT_EQ(std::to_integer<int>(raw[6]), 104);
    EXPECT_EQ(std::to_integer<int>(raw[8]), 42);
    EXPECT_EQ(std::to_integer<int>(raw[12]), 0x3F);
    persistent_state back = decode(raw).value();
    EXPECT_EQ(back.sequence, 42U);
    back.sequence = s.sequence;
    EXPECT_EQ(back, s);
    // Default state encodes as "nothing valid".
    const persistent_state empty = decode(encode(persistent_state{}, 0).value()).value();
    EXPECT_FALSE(empty.last_known_good_valid || empty.rtc_set_valid || empty.rtc_calibration_valid);
}

TEST(persistent_state, golden_record)
{
    // Pin the on-media format: any layout change must bump the version.
    persistent_state s{};
    s.last_known_good_valid = true;
    s.last_known_good = calendar::posix_instant{1, 2};
    const record_bytes raw = encode(s, 7).value();
    const std::array<uint8_t, 32> head{0x43, 0x48, 0x52, 0x53, 1, 0, 104, 0, 7, 0, 0,
                                       0,    1,    0,    0,    0, 1, 0,   0, 0, 0, 0,
                                       0,    0,    2,    0,    0, 0, 0,   0, 0, 0};
    for (std::size_t i = 0; i < head.size(); ++i)
    {
        EXPECT_EQ(std::to_integer<uint8_t>(raw[i]), head[i]) << i;
    }
    const uint32_t crc = crc32(std::span<const std::byte>{raw.data(), 100});
    EXPECT_EQ(std::to_integer<uint8_t>(raw[100]), crc & 0xFFU);
    EXPECT_EQ(std::to_integer<uint8_t>(raw[103]), crc >> 24);
}

TEST(persistent_state, every_single_bit_flip_is_detected)
{
    const record_bytes good = encode(sample(), 9).value();
    for (std::size_t bit = 0; bit < good.size() * 8; ++bit)
    {
        record_bytes bad = good;
        bad[bit / 8] ^= std::byte{static_cast<uint8_t>(1U << (bit % 8))};
        EXPECT_FALSE(decode(bad).has_value()) << bit;
    }
}

TEST(persistent_state, version_and_field_checks)
{
    record_bytes raw = encode(sample(), 1).value();
    raw[4] = std::byte{2};
    const uint32_t crc = crc32(std::span<const std::byte>{raw.data(), 100});
    for (std::size_t i = 0; i < 4; ++i)
    {
        raw[100 + i] = static_cast<std::byte>(crc >> (8 * i));
    }
    EXPECT_EQ(decode(raw).error(), errc::not_supported);
    EXPECT_EQ(decode(std::span<const std::byte>{raw.data(), 50}).error(), errc::malformed);

    persistent_state s = sample();
    s.last_known_good.nanoseconds = 1'000'000'000;
    EXPECT_EQ(encode(s, 0).error(), errc::invalid_argument);
    s = sample();
    s.rtc_set_uncertainty = nanoseconds{-1};
    EXPECT_EQ(encode(s, 0).error(), errc::invalid_argument);
    s = sample();
    s.rtc_frequency = frequency_offset::from_ppb(2'000'000); // 2000 ppm
    EXPECT_EQ(encode(s, 0).error(), errc::invalid_argument);
}

struct store_fixture : ::testing::Test
{
    std::array<std::byte, 300> memory{};
    ram_storage storage{memory};
};

TEST_F(store_fixture, empty_storage_has_no_record)
{
    persistent_store store{storage};
    EXPECT_EQ(store.load().error(), errc::not_found);
    std::array<std::byte, 100> tiny{};
    ram_storage small{tiny};
    persistent_store too_small{small};
    EXPECT_EQ(too_small.load().error(), errc::out_of_range);
    EXPECT_EQ(too_small.save(sample()), errc::out_of_range);
}

TEST_F(store_fixture, alternates_slots_and_returns_newest)
{
    persistent_store store{storage, 10};
    persistent_state s = sample();
    for (int i = 0; i < 5; ++i)
    {
        s.temperature_centi_c = static_cast<int16_t>(i);
        ASSERT_EQ(store.save(s), errc::ok);
        persistent_store fresh{storage, 10};
        const persistent_state got = fresh.load().value();
        EXPECT_EQ(got.temperature_centi_c, i);
        EXPECT_EQ(got.sequence, static_cast<uint32_t>(i + 1));
    }
    EXPECT_EQ(storage.writes(), 5U);
    EXPECT_EQ(memory[0], std::byte{0}); // nothing written before the base offset
}

TEST_F(store_fixture, torn_write_keeps_previous_record)
{
    persistent_store store{storage};
    persistent_state s = sample();
    s.temperature_centi_c = 1;
    ASSERT_EQ(store.save(s), errc::ok);
    s.temperature_centi_c = 2;
    ASSERT_EQ(store.save(s), errc::ok);
    for (std::size_t cut : {0U, 1U, 50U, 103U})
    {
        persistent_store reboot{storage};
        const persistent_state before = reboot.load().value();
        persistent_state next = before;
        next.temperature_centi_c = static_cast<int16_t>(before.temperature_centi_c + 100);
        storage.tear_next_write(cut);
        EXPECT_EQ(reboot.save(next), errc::unavailable);
        persistent_store after{storage};
        EXPECT_EQ(after.load().value().temperature_centi_c, before.temperature_centi_c) << cut;
    }
}

TEST_F(store_fixture, sequence_wraps)
{
    persistent_store store{storage};
    // Seed slot 0 with sequence 0xFFFFFFFF, then save: the new record (sequence 0) must win.
    const record_bytes raw = encode(sample(), 0xFFFF'FFFFU).value();
    std::memcpy(memory.data(), raw.data(), raw.size());
    ASSERT_EQ(store.load().value().sequence, 0xFFFF'FFFFU);
    persistent_state s = sample();
    s.temperature_centi_c = 77;
    ASSERT_EQ(store.save(s), errc::ok);
    persistent_store fresh{storage};
    const persistent_state got = fresh.load().value();
    EXPECT_EQ(got.sequence, 0U);
    EXPECT_EQ(got.temperature_centi_c, 77);
}

TEST_F(store_fixture, write_failure_is_reported)
{
    persistent_store store{storage};
    storage.fail_writes(true);
    EXPECT_EQ(store.save(sample()), errc::unavailable);
    EXPECT_EQ(store.load().error(), errc::not_found);
}

} // namespace
} // namespace chronos::rtc
