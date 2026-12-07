// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timestamp.hpp
/// @brief NTP short, timestamp and date formats (RFC 5905 §6) and their mapping to POSIX time.
///
/// NTP timestamps carry seconds modulo 2^32 since the prime epoch 1900-01-01 00:00:00 UTC; the
/// era (which 136-year window a timestamp belongs to) is not on the wire. Chronos never guesses
/// the era: every conversion to realtime takes an explicit @ref era_pivot, and the result is the
/// unique instant congruent to the timestamp that lies in [pivot, pivot + 2^32 s). With a pivot
/// in the past the 2036 rollover (NTP era 0 -> 1) is handled without special cases.
///
/// Realtime here is POSIX time (UTC without leap seconds), so NTP seconds map to it by a fixed
/// offset of 2 208 988 800 s (RFC 5905 Figure 4). All conversions are integer-only and
/// round-trip exactly at nanosecond resolution.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"
#include "chronos/core/u128.hpp"

#include <cstdint>

namespace chronos::ntp
{

/// @brief Seconds from the NTP prime epoch (1900) to the Unix epoch (1970), RFC 5905 Figure 4.
inline constexpr int64_t k_ntp_unix_offset_s = 2'208'988'800;
inline constexpr int64_t k_ns_per_s = 1'000'000'000;
/// @brief Length of one NTP era in seconds.
inline constexpr int64_t k_era_seconds = int64_t{1} << 32;

// ── short format (16.16, unsigned) ──────────────────────────────

/// @brief NTP short format: 16-bit seconds and 16-bit fraction (root delay/dispersion).
struct short_format
{
    uint32_t raw{0};

    [[nodiscard]] constexpr bool operator==(const short_format&) const noexcept = default;

    /// @brief Nanoseconds represented, rounded to nearest.
    [[nodiscard]] constexpr nanoseconds to_ns() const noexcept
    {
        return nanoseconds{static_cast<int64_t>(
            (static_cast<uint64_t>(raw) * static_cast<uint64_t>(k_ns_per_s) + (1U << 15U)) >>
            16U)};
    }

    /// @brief Encode an error bound, rounding up (never understates) and saturating at the
    ///        format maximum (about 65536 s). Negative inputs encode as zero.
    [[nodiscard]] static constexpr short_format from_ns_ceil(nanoseconds v) noexcept
    {
        if (v.count() <= 0)
        {
            return short_format{0};
        }
        const auto ns = static_cast<uint64_t>(v.count());
        constexpr uint64_t k_max_ns = 65'536ULL * static_cast<uint64_t>(k_ns_per_s);
        if (ns >= k_max_ns)
        {
            return short_format{UINT32_MAX};
        }
        const uint64_t units = ((ns << 16U) + static_cast<uint64_t>(k_ns_per_s) - 1U) /
                               static_cast<uint64_t>(k_ns_per_s);
        return short_format{units > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(units)};
    }
};

// ── timestamp format (32.32, unsigned, era implicit) ────────────

/// @brief NTP 64-bit timestamp: seconds modulo 2^32 since 1900 plus a 2^-32 s fraction.
///        The value zero means "unknown / not set" (RFC 5905 §6).
struct timestamp64
{
    uint64_t raw{0};

    [[nodiscard]] constexpr bool operator==(const timestamp64&) const noexcept = default;

    [[nodiscard]] constexpr uint32_t seconds() const noexcept
    {
        return static_cast<uint32_t>(raw >> 32U);
    }
    [[nodiscard]] constexpr uint32_t fraction() const noexcept
    {
        return static_cast<uint32_t>(raw);
    }
    [[nodiscard]] constexpr bool is_zero() const noexcept
    {
        return raw == 0U;
    }
    [[nodiscard]] static constexpr timestamp64 from_parts(uint32_t s, uint32_t f) noexcept
    {
        return timestamp64{(static_cast<uint64_t>(s) << 32U) | f};
    }
};

/// @brief Nanoseconds (0..1e9 inclusive; 1e9 means carry one second) for a 2^-32 s fraction,
///        rounded to nearest.
[[nodiscard]] constexpr uint32_t fraction_to_ns(uint32_t fraction) noexcept
{
    return static_cast<uint32_t>(
        (static_cast<uint64_t>(fraction) * static_cast<uint64_t>(k_ns_per_s) + (1ULL << 31U)) >>
        32U);
}

/// @brief 2^-32 s fraction for @p ns (< 1e9), rounded to nearest. Round-trips exactly with
///        fraction_to_ns because one nanosecond spans more than four fraction units.
[[nodiscard]] constexpr uint32_t ns_to_fraction(uint32_t ns) noexcept
{
    return static_cast<uint32_t>(
        ((static_cast<uint64_t>(ns) << 32U) + static_cast<uint64_t>(k_ns_per_s / 2)) /
        static_cast<uint64_t>(k_ns_per_s));
}

/// @brief Signed difference @p a - @p b in nanoseconds (rounded to nearest), computed as a
///        two's-complement 64-bit difference as RFC 5905 §6 requires. Correct when the true
///        difference is within +/-68 years, including across an era boundary.
[[nodiscard]] constexpr nanoseconds difference(timestamp64 a, timestamp64 b) noexcept
{
    const uint64_t d = a.raw - b.raw;
    const bool negative = (d >> 63U) != 0U;
    const uint64_t mag = negative ? (~d + 1U) : d;
    const core::u128 p = core::add(core::mul_64x64(mag, static_cast<uint64_t>(k_ns_per_s)),
                                   uint64_t{1} << 31U);
    const auto ns = static_cast<int64_t>(core::shr(p, 32U).lo);
    return nanoseconds{negative ? -ns : ns};
}

/// @brief Add a signed nanosecond offset to a timestamp (modulo 2^32 s, like the wire format).
[[nodiscard]] constexpr timestamp64 add(timestamp64 t, nanoseconds offset) noexcept
{
    const int64_t v = offset.count();
    const uint64_t mag = (v < 0) ? (~static_cast<uint64_t>(v) + 1U) : static_cast<uint64_t>(v);
    uint64_t rem = 0;
    const core::u128 units =
        core::div_128_64(core::add(core::shl(core::u128{0, mag}, 32U),
                                   static_cast<uint64_t>(k_ns_per_s / 2)),
                         static_cast<uint64_t>(k_ns_per_s), rem);
    return timestamp64{(v < 0) ? t.raw - units.lo : t.raw + units.lo};
}

// ── era mapping ─────────────────────────────────────────────────

/// @brief Start of the 2^32-second window that received timestamps are mapped into.
///
/// Choose a pivot no later than the earliest time the system can plausibly run at, for example
/// the firmware build date or a persisted lower bound; timestamps then decode correctly for
/// about 136 years after it.
struct era_pivot
{
    int64_t unix_seconds{0};

    [[nodiscard]] constexpr bool operator==(const era_pivot&) const noexcept = default;

    /// @brief Window centred on @p now (now - 2^31 s .. now + 2^31 s), the RFC 5905 §6 rule
    ///        "client set within 68 years of the server".
    [[nodiscard]] static constexpr era_pivot centred_on(realtime_time now) noexcept
    {
        const int64_t ns = now.time_since_epoch().count();
        const int64_t s = (ns >= 0) ? ns / k_ns_per_s : -((-(ns + 1)) / k_ns_per_s) - 1;
        return era_pivot{s - (int64_t{1} << 31)};
    }
};

/// @brief 2024-01-01T00:00:00Z: default window [2024, 2160) used when no better lower bound
///        (such as a trusted realtime) is available.
inline constexpr era_pivot k_default_era_pivot{1'704'067'200};

/// @brief Map a wire timestamp onto realtime within the pivot's window.
/// @return errc::overflow when the result does not fit the int64-nanosecond realtime range.
[[nodiscard]] constexpr result<realtime_time> to_realtime(timestamp64 t, era_pivot pivot) noexcept
{
    // Leave 2^20 s of headroom so callers can add bounded intervals to the result.
    constexpr int64_t k_limit_s = INT64_MAX / k_ns_per_s - k_era_seconds - (int64_t{1} << 20);
    if (pivot.unix_seconds > k_limit_s || pivot.unix_seconds < -k_limit_s)
    {
        return errc::overflow;
    }
    // Seconds-in-era of the pivot, then the forward distance from it modulo 2^32.
    const int64_t pivot_ntp = pivot.unix_seconds + k_ntp_unix_offset_s;
    const auto pivot_mod = static_cast<uint32_t>(static_cast<uint64_t>(pivot_ntp));
    const uint32_t forward = t.seconds() - pivot_mod;
    const int64_t unix_s = pivot.unix_seconds + static_cast<int64_t>(forward);
    return realtime_time{
        nanoseconds{unix_s * k_ns_per_s + static_cast<int64_t>(fraction_to_ns(t.fraction()))}};
}

/// @brief Encode realtime as a wire timestamp (the era is discarded).
[[nodiscard]] constexpr timestamp64 from_realtime(realtime_time t) noexcept
{
    const int64_t ns = t.time_since_epoch().count();
    int64_t s = ns / k_ns_per_s;
    int64_t sub = ns % k_ns_per_s;
    if (sub < 0)
    {
        sub += k_ns_per_s;
        --s;
    }
    const auto ntp_s = static_cast<uint32_t>(static_cast<uint64_t>(s + k_ntp_unix_offset_s));
    return timestamp64::from_parts(ntp_s, ns_to_fraction(static_cast<uint32_t>(sub)));
}

// ── date format (128-bit, era explicit) ─────────────────────────

/// @brief NTP date format (RFC 5905 Figure 3): signed era, era offset and a 64-bit fraction.
struct date128
{
    int32_t era{0};
    uint32_t offset{0};
    uint64_t fraction{0};

    [[nodiscard]] constexpr bool operator==(const date128&) const noexcept = default;

    /// @brief The wire timestamp of this date (era dropped, fraction rounded to 32 bits).
    [[nodiscard]] constexpr timestamp64 to_timestamp() const noexcept
    {
        uint64_t raw = (static_cast<uint64_t>(offset) << 32U) + (fraction >> 32U);
        raw += (fraction >> 31U) & 1U;
        return timestamp64{raw};
    }
};

/// @brief Exact conversion of realtime to the date format (any int64-nanosecond instant).
[[nodiscard]] constexpr date128 to_date(realtime_time t) noexcept
{
    const int64_t ns = t.time_since_epoch().count();
    int64_t s = ns / k_ns_per_s;
    int64_t sub = ns % k_ns_per_s;
    if (sub < 0)
    {
        sub += k_ns_per_s;
        --s;
    }
    const int64_t total = s + k_ntp_unix_offset_s;
    date128 d;
    d.era = static_cast<int32_t>(total >> 32); // arithmetic shift: floor division by 2^32
    d.offset = static_cast<uint32_t>(static_cast<uint64_t>(total));
    uint64_t rem = 0;
    const core::u128 q = core::div_128_64(
        core::add(core::u128{static_cast<uint64_t>(sub), 0}, static_cast<uint64_t>(k_ns_per_s / 2)),
        static_cast<uint64_t>(k_ns_per_s), rem);
    d.fraction = q.lo;
    return d;
}

/// @brief Exact conversion of a date back to realtime (nanoseconds rounded to nearest).
/// @return errc::overflow when outside the int64-nanosecond realtime range.
[[nodiscard]] constexpr result<realtime_time> from_date(date128 d) noexcept
{
    // int64 nanoseconds span about +/-2.1 eras around 1970; reject far eras before multiplying.
    if (d.era < -4 || d.era > 4)
    {
        return errc::overflow;
    }
    const int64_t total = (static_cast<int64_t>(d.era) * k_era_seconds) + d.offset;
    const int64_t unix_s = total - k_ntp_unix_offset_s;
    const core::u128 p = core::add(core::mul_64x64(d.fraction, static_cast<uint64_t>(k_ns_per_s)),
                                   core::u128{0, uint64_t{1} << 63U});
    const auto sub = static_cast<int64_t>(p.hi); // 0..1e9
    if (unix_s > (INT64_MAX - sub) / k_ns_per_s || unix_s < INT64_MIN / k_ns_per_s + 1)
    {
        return errc::overflow;
    }
    return realtime_time{nanoseconds{unix_s * k_ns_per_s + sub}};
}

// ── log2 quantities ─────────────────────────────────────────────

/// @brief 2^@p exponent seconds in nanoseconds, rounded up, saturating at 2^34 s. Used for
///        precision and poll exponents.
[[nodiscard]] constexpr nanoseconds log2_to_ns(int8_t exponent) noexcept
{
    if (exponent >= 33)
    {
        return nanoseconds{k_ns_per_s << 33};
    }
    if (exponent >= 0)
    {
        return nanoseconds{k_ns_per_s << exponent};
    }
    const int shift = -static_cast<int>(exponent);
    if (shift >= 62)
    {
        return nanoseconds{1};
    }
    const int64_t div = int64_t{1} << shift;
    return nanoseconds{(k_ns_per_s + div - 1) / div};
}

} // namespace chronos::ntp
