// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/linux/posix_clocksource.hpp"

#include <time.h>

#include <algorithm>
#include <cstdint>

namespace chronos::adapters::linux_host
{

int to_clockid(posix_clock c) noexcept
{
    switch (c)
    {
    case posix_clock::monotonic:
        return CLOCK_MONOTONIC;
    case posix_clock::boottime:
        return CLOCK_BOOTTIME;
    case posix_clock::monotonic_raw:
    default:
        return CLOCK_MONOTONIC_RAW;
    }
}

uint64_t read_clock_ns(posix_clock c) noexcept
{
    timespec ts{};
    if (clock_gettime(to_clockid(c), &ts) != 0)
    {
        return 0U;
    }
    return (static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000U) + static_cast<uint64_t>(ts.tv_nsec);
}

posix_clocksource::posix_clocksource(posix_clock which) noexcept
    : m_which(which)
{
    timespec res{};
    if (clock_getres(to_clockid(which), &res) != 0)
    {
        return;
    }
    m_info.frequency_hz = 1'000'000'000U;
    m_info.width_bits = 64U;
    m_info.direction = ::chronos::clocksource::count_direction::up;
    m_info.flags = ::chronos::clocksource::clocksource_flags::stable;
    if (which == posix_clock::monotonic)
    {
        m_info.flags = m_info.flags | ::chronos::clocksource::clocksource_flags::frequency_may_change;
    }
    else if (which == posix_clock::boottime)
    {
        m_info.flags = m_info.flags | ::chronos::clocksource::clocksource_flags::frequency_may_change |
                       ::chronos::clocksource::clocksource_flags::continues_in_suspend;
    }
    // Typical cost: minimum over a few back-to-back pairs (informational only).
    uint64_t best = UINT64_MAX;
    for (int i = 0; i < 8; ++i)
    {
        const uint64_t a = read_clock_ns(which);
        const uint64_t b = read_clock_ns(which);
        best = std::min(best, b - a);
    }
    m_info.read_latency = nanoseconds{static_cast<int64_t>(best)};
}

uint64_t posix_clocksource::read() const noexcept
{
    return read_clock_ns(m_which);
}

const ::chronos::clocksource::clocksource_info& posix_clocksource::info() const noexcept
{
    return m_info;
}

} // namespace chronos::adapters::linux_host
