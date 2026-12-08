// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file time.hpp
/// @brief Durations, clock domains and domain-tagged time points.
///
/// Every timestamp carries its clock domain in its type, so arithmetic between incompatible
/// domains (for example monotonic and realtime) fails to compile. Crossing domains requires an
/// explicit conversion through the object that owns the relationship (normally the timekeeper).

#pragma once

#include <cstdint>
#include <ratio>

#if defined(CHRONOS_FREESTANDING)
#include "chronos/core/detail/fs_chrono.hpp"
#else
#include <chrono>
#endif

namespace chronos
{

// ── durations ───────────────────────────────────────────────────

/// @brief Canonical signed duration: int64 nanoseconds (about +/-292 years).
#if defined(CHRONOS_FREESTANDING)
using nanoseconds = detail::duration<int64_t, std::nano>;
using microseconds = detail::duration<int64_t, std::micro>;
using milliseconds = detail::duration<int64_t, std::milli>;
using seconds = detail::duration<int64_t>;
using hours = detail::duration<int64_t, std::ratio<3600>>;
#else
using nanoseconds = std::chrono::duration<int64_t, std::nano>;
using microseconds = std::chrono::duration<int64_t, std::micro>;
using milliseconds = std::chrono::duration<int64_t, std::milli>;
using seconds = std::chrono::duration<int64_t>;
using hours = std::chrono::hours;
#endif

/// @brief Fixed-point frequency offset in parts per billion scaled by 2^16 (ppb << 16).
///
/// One unit is about 1.5e-14 relative; int64 range covers any physically meaningful offset.
struct frequency_offset
{
    static constexpr int64_t k_scale = int64_t{1} << 16;

    int64_t scaled_ppb{0};

    [[nodiscard]] static constexpr frequency_offset from_ppb(int64_t ppb) noexcept
    {
        return frequency_offset{ppb * k_scale};
    }

    [[nodiscard]] constexpr int64_t ppb() const noexcept
    {
        return scaled_ppb / k_scale;
    }

    [[nodiscard]] constexpr bool operator==(const frequency_offset&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const frequency_offset&) const noexcept = default;
};

// ── clock domains ───────────────────────────────────────────────

/// @brief Runtime identifier for the built-in clock domains (used by POSIX-style lookups).
enum class clock_id : uint8_t
{
    raw_monotonic = 0, ///< Hardware counter scaled by nominal frequency; never adjusted.
    monotonic = 1,     ///< Frequency/slew disciplined; never steps; excludes suspend.
    boottime = 2,      ///< Monotonic plus time spent suspended (when the platform reports it).
    realtime = 3,      ///< POSIX time since 1970-01-01 (UTC without leap seconds); may step.
    tai = 4,           ///< International Atomic Time since 1970-01-01 00:00:00 TAI.
};

inline constexpr uint8_t k_clock_id_count = 5U;

/// @brief Common shape of a clock domain tag. Domains are not std clocks: they have no static
///        now(); the owning timekeeper instance supplies readings.
template <typename Tag, bool Steady>
struct domain
{
    using rep = int64_t;
    using period = std::nano;
    using duration = nanoseconds;
#if defined(CHRONOS_FREESTANDING)
    using time_point = detail::time_point<Tag, nanoseconds>;
#else
    using time_point = std::chrono::time_point<Tag, nanoseconds>;
#endif
    static constexpr bool is_steady = Steady;
};

struct raw_monotonic_domain : domain<raw_monotonic_domain, true>
{
    static constexpr clock_id id = clock_id::raw_monotonic;
};
struct monotonic_domain : domain<monotonic_domain, true>
{
    static constexpr clock_id id = clock_id::monotonic;
};
struct boottime_domain : domain<boottime_domain, true>
{
    static constexpr clock_id id = clock_id::boottime;
};
struct realtime_domain : domain<realtime_domain, false>
{
    static constexpr clock_id id = clock_id::realtime;
};
struct tai_domain : domain<tai_domain, false>
{
    static constexpr clock_id id = clock_id::tai;
};

/// @brief Point in time in clock domain @p Domain, nanosecond resolution.
template <typename Domain>
#if defined(CHRONOS_FREESTANDING)
using time_point = detail::time_point<Domain, nanoseconds>;
#else
using time_point = std::chrono::time_point<Domain, nanoseconds>;
#endif

using raw_monotonic_time = time_point<raw_monotonic_domain>;
using monotonic_time = time_point<monotonic_domain>;
using boottime_time = time_point<boottime_domain>;
using realtime_time = time_point<realtime_domain>;
using tai_time = time_point<tai_domain>;

/// @brief Timestamp with an explicit symmetric uncertainty bound (one-sided half-width).
template <typename Domain>
struct timestamp
{
    time_point<Domain> time{};
    nanoseconds uncertainty{0};
};

/// @brief Hardware counter value in the units of one specific counter.
///
/// Ticks of different counters are not comparable; the counter that produced the value owns
/// its conversion to nanoseconds.
struct ticks
{
    uint64_t value{0};

    [[nodiscard]] constexpr bool operator==(const ticks&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const ticks&) const noexcept = default;
};

/// @brief Rounding direction for conversions that lose precision.
enum class rounding : uint8_t
{
    toward_zero, ///< Truncate.
    nearest,     ///< Round half away from zero.
    down,        ///< Toward negative infinity.
    up,          ///< Toward positive infinity (use when programming alarms: never early).
};

} // namespace chronos
