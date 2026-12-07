// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/rtc/persistent_state.hpp"

namespace chronos::rtc
{
namespace
{

constexpr std::array<std::byte, 4> k_magic{std::byte{'C'}, std::byte{'H'}, std::byte{'R'},
                                           std::byte{'S'}};
constexpr std::size_t k_crc_offset = 100;

constexpr uint32_t f_last_known_good = 1U << 0;
constexpr uint32_t f_rtc_set = 1U << 1;
constexpr uint32_t f_rtc_calibration = 1U << 2;
constexpr uint32_t f_clock_calibration = 1U << 3;
constexpr uint32_t f_temperature = 1U << 4;
constexpr uint32_t f_tai = 1U << 5;
constexpr uint32_t k_known_flags = 0x3FU;

/// Calibration values beyond 1000 ppm are not physically meaningful for a clock crystal and
/// most likely corruption.
constexpr int64_t k_max_scaled_ppb = int64_t{1'000'000} * frequency_offset::k_scale;

void put_u(record_bytes& b, std::size_t off, uint64_t v, std::size_t n) noexcept
{
    for (std::size_t i = 0; i < n; ++i)
    {
        b[off + i] = static_cast<std::byte>(v >> (8U * i));
    }
}

[[nodiscard]] uint64_t get_u(std::span<const std::byte> b, std::size_t off, std::size_t n) noexcept
{
    uint64_t v = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        v |= static_cast<uint64_t>(std::to_integer<uint8_t>(b[off + i])) << (8U * i);
    }
    return v;
}

void put_i64(record_bytes& b, std::size_t off, int64_t v) noexcept
{
    put_u(b, off, static_cast<uint64_t>(v), 8);
}

[[nodiscard]] int64_t get_i64(std::span<const std::byte> b, std::size_t off) noexcept
{
    return static_cast<int64_t>(get_u(b, off, 8));
}

[[nodiscard]] int16_t get_i16(std::span<const std::byte> b, std::size_t off) noexcept
{
    return static_cast<int16_t>(static_cast<uint16_t>(get_u(b, off, 2)));
}

[[nodiscard]] bool frequency_ok(frequency_offset f) noexcept
{
    return f.scaled_ppb <= k_max_scaled_ppb && f.scaled_ppb >= -k_max_scaled_ppb;
}

[[nodiscard]] bool fields_ok(const persistent_state& s) noexcept
{
    return s.last_known_good.nanoseconds < calendar::k_ns_per_s &&
           s.rtc_last_set.nanoseconds < calendar::k_ns_per_s &&
           s.last_known_good_uncertainty.count() >= 0 && s.rtc_set_uncertainty.count() >= 0 &&
           frequency_ok(s.rtc_frequency) && frequency_ok(s.clock_frequency) &&
           frequency_ok(s.rtc_frequency_uncertainty) &&
           frequency_ok(s.clock_frequency_uncertainty) &&
           s.rtc_frequency_uncertainty.scaled_ppb >= 0 &&
           s.clock_frequency_uncertainty.scaled_ppb >= 0;
}

/// Serial-number "a is newer than b" with wrap-around.
[[nodiscard]] bool newer(uint32_t a, uint32_t b) noexcept
{
    return a != b && (a - b) < 0x8000'0000U;
}

} // namespace

uint32_t crc32(std::span<const std::byte> data) noexcept
{
    uint32_t crc = 0xFFFF'FFFFU;
    for (const std::byte byte : data)
    {
        crc ^= std::to_integer<uint8_t>(byte);
        for (int bit = 0; bit < 8; ++bit)
        {
            crc = (crc & 1U) != 0U ? (crc >> 1) ^ 0xEDB8'8320U : crc >> 1;
        }
    }
    return crc ^ 0xFFFF'FFFFU;
}

result<record_bytes> encode(const persistent_state& s, uint32_t sequence) noexcept
{
    if (!fields_ok(s))
    {
        return errc::invalid_argument;
    }
    record_bytes b{};
    for (std::size_t i = 0; i < k_magic.size(); ++i)
    {
        b[i] = k_magic[i];
    }
    put_u(b, 4, k_record_version, 2);
    put_u(b, 6, k_record_size, 2);
    put_u(b, 8, sequence, 4);
    uint32_t flags = 0;
    flags |= s.last_known_good_valid ? f_last_known_good : 0U;
    flags |= s.rtc_set_valid ? f_rtc_set : 0U;
    flags |= s.rtc_calibration_valid ? f_rtc_calibration : 0U;
    flags |= s.clock_calibration_valid ? f_clock_calibration : 0U;
    flags |= s.temperature_valid ? f_temperature : 0U;
    flags |= s.tai_offset_valid ? f_tai : 0U;
    put_u(b, 12, flags, 4);
    put_i64(b, 16, s.last_known_good.seconds);
    put_u(b, 24, s.last_known_good.nanoseconds, 4);
    put_u(b, 28, static_cast<uint16_t>(s.temperature_centi_c), 2);
    put_u(b, 30, static_cast<uint16_t>(s.tai_minus_utc_s), 2);
    put_i64(b, 32, s.last_known_good_uncertainty.count());
    put_i64(b, 40, s.rtc_last_set.seconds);
    put_u(b, 48, s.rtc_last_set.nanoseconds, 4);
    put_i64(b, 56, s.rtc_set_uncertainty.count());
    put_i64(b, 64, s.rtc_frequency.scaled_ppb);
    put_i64(b, 72, s.rtc_frequency_uncertainty.scaled_ppb);
    put_i64(b, 80, s.clock_frequency.scaled_ppb);
    put_i64(b, 88, s.clock_frequency_uncertainty.scaled_ppb);
    put_u(b, k_crc_offset, crc32(std::span<const std::byte>{b.data(), k_crc_offset}), 4);
    return b;
}

result<persistent_state> decode(std::span<const std::byte> b) noexcept
{
    if (b.size() < k_record_size)
    {
        return errc::malformed;
    }
    for (std::size_t i = 0; i < k_magic.size(); ++i)
    {
        if (b[i] != k_magic[i])
        {
            return errc::malformed;
        }
    }
    if (get_u(b, 6, 2) != k_record_size)
    {
        return errc::malformed;
    }
    if (get_u(b, k_crc_offset, 4) != crc32(b.first(k_crc_offset)))
    {
        return errc::malformed;
    }
    if (get_u(b, 4, 2) != k_record_version)
    {
        return errc::not_supported;
    }
    const auto flags = static_cast<uint32_t>(get_u(b, 12, 4));
    if ((flags & ~k_known_flags) != 0U || get_u(b, 52, 4) != 0U || get_u(b, 96, 4) != 0U)
    {
        return errc::rejected;
    }
    persistent_state s{};
    s.sequence = static_cast<uint32_t>(get_u(b, 8, 4));
    s.last_known_good_valid = (flags & f_last_known_good) != 0U;
    s.rtc_set_valid = (flags & f_rtc_set) != 0U;
    s.rtc_calibration_valid = (flags & f_rtc_calibration) != 0U;
    s.clock_calibration_valid = (flags & f_clock_calibration) != 0U;
    s.temperature_valid = (flags & f_temperature) != 0U;
    s.tai_offset_valid = (flags & f_tai) != 0U;
    s.last_known_good =
        calendar::posix_instant{get_i64(b, 16), static_cast<uint32_t>(get_u(b, 24, 4))};
    s.temperature_centi_c = get_i16(b, 28);
    s.tai_minus_utc_s = get_i16(b, 30);
    s.last_known_good_uncertainty = nanoseconds{get_i64(b, 32)};
    s.rtc_last_set =
        calendar::posix_instant{get_i64(b, 40), static_cast<uint32_t>(get_u(b, 48, 4))};
    s.rtc_set_uncertainty = nanoseconds{get_i64(b, 56)};
    s.rtc_frequency = frequency_offset{get_i64(b, 64)};
    s.rtc_frequency_uncertainty = frequency_offset{get_i64(b, 72)};
    s.clock_frequency = frequency_offset{get_i64(b, 80)};
    s.clock_frequency_uncertainty = frequency_offset{get_i64(b, 88)};
    if (!fields_ok(s))
    {
        return errc::rejected;
    }
    return s;
}

// ── store ───────────────────────────────────────────────────────

persistent_store::persistent_store(byte_storage& storage, std::size_t base_offset) noexcept
    : m_storage(storage)
    , m_base(base_offset)
{
}

result<persistent_state> persistent_store::load() noexcept
{
    if (m_storage.size() < m_base || m_storage.size() - m_base < 2 * k_record_size)
    {
        return errc::out_of_range;
    }
    bool found = false;
    persistent_state best{};
    for (uint8_t slot = 0; slot < 2U; ++slot)
    {
        record_bytes raw{};
        const errc e = m_storage.read(m_base + slot * k_record_size, raw);
        if (e != errc::ok)
        {
            return e;
        }
        const result<persistent_state> r = decode(raw);
        if (r && (!found || newer(r.value().sequence, best.sequence)))
        {
            best = r.value();
            found = true;
            m_newest_slot = slot;
        }
    }
    if (!found)
    {
        return errc::not_found;
    }
    m_sequence = best.sequence;
    return best;
}

errc persistent_store::save(const persistent_state& state) noexcept
{
    if (m_storage.size() < m_base || m_storage.size() - m_base < 2 * k_record_size)
    {
        return errc::out_of_range;
    }
    const uint32_t next = m_sequence + 1U;
    const result<record_bytes> raw = encode(state, next);
    if (!raw)
    {
        return raw.error();
    }
    const uint8_t slot = m_newest_slot == 0U ? uint8_t{1} : uint8_t{0};
    const errc e = m_storage.write(m_base + slot * k_record_size, raw.value());
    if (e != errc::ok)
    {
        return e;
    }
    m_sequence = next;
    m_newest_slot = slot;
    return errc::ok;
}

} // namespace chronos::rtc
