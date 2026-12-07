// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file posix_clocksource.hpp
/// @brief Clocksource over POSIX clock_gettime() for Linux hosts.
///
/// Required platform capabilities: clock_gettime() with CLOCK_MONOTONIC_RAW (Linux >= 2.6.28),
/// CLOCK_MONOTONIC or CLOCK_BOOTTIME (Linux >= 2.6.39). The adapter never touches TSC, CNTVCT or
/// any other CPU counter directly: it is the portable path, and whatever counter the kernel's vDSO
/// uses underneath is the kernel's concern. For a direct generic-timer read on AArch64 see
/// chronos/adapters/aarch64/generic_timer.hpp.
///
/// Context: read() is thread-safe, lock-free and async-signal-safe (clock_gettime is listed as
/// async-signal-safe by POSIX). SMP: the kernel guarantees these clocks are system-wide and
/// monotonic across CPUs, so the per_cpu flag is never set.
///
/// Ticks are nanoseconds of the selected kernel clock (frequency 1 GHz, 64 bits wide).
///
/// Validated: host unit tests (monotonicity across threads, agreement with clock_gettime,
/// timekeeper driven by this source against the kernel clock), also under qemu-aarch64.

#pragma once

#include "chronos/clocksource/clocksource.hpp"

#include <cstdint>

namespace chronos::adapters::linux_host
{

/// @brief Which kernel clock backs the counter.
enum class posix_clock : uint8_t
{
    monotonic_raw, ///< CLOCK_MONOTONIC_RAW: never slewed by NTP; recommended for Chronos.
    monotonic,     ///< CLOCK_MONOTONIC: slewed by the host's NTP daemon (frequency_may_change).
    boottime,      ///< CLOCK_BOOTTIME: like monotonic, but counts system suspend.
};

/// @brief Return the clockid_t value for @p c.
[[nodiscard]] int to_clockid(posix_clock c) noexcept;

/// @brief Read the kernel clock @p c in nanoseconds (0 if the clock is unavailable).
[[nodiscard]] uint64_t read_clock_ns(posix_clock c) noexcept;

class posix_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    /// @brief Probe the clock and measure the typical read latency (minimum of a few reads).
    explicit posix_clocksource(posix_clock which = posix_clock::monotonic_raw) noexcept;

    posix_clocksource(const posix_clocksource&) = delete;
    posix_clocksource& operator=(const posix_clocksource&) = delete;

    /// @brief Nanoseconds of the selected clock.
    [[nodiscard]] uint64_t read() const noexcept override;
    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override;

    /// @brief False if the kernel rejected the clock (info().frequency_hz is then 0, so a
    ///        timekeeper refuses it in init()).
    [[nodiscard]] bool valid() const noexcept
    {
        return m_info.frequency_hz != 0U;
    }

    [[nodiscard]] posix_clock which() const noexcept
    {
        return m_which;
    }

private:
    posix_clock m_which;
    ::chronos::clocksource::clocksource_info m_info{};
};

} // namespace chronos::adapters::linux_host
