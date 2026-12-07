// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/clock_control.hpp"

#include "chronos/timekeeping/timekeeper.hpp"

namespace chronos::discipline
{

monotonic_time timekeeper_clock::monotonic_now() const noexcept
{
    return m_tk.monotonic_now();
}

realtime_time timekeeper_clock::to_realtime(monotonic_time t) const noexcept
{
    return m_tk.to_realtime(t);
}

frequency_offset timekeeper_clock::frequency() const noexcept
{
    return m_tk.frequency();
}

frequency_offset timekeeper_clock::max_frequency() const noexcept
{
    return frequency_offset::from_ppb(int64_t{m_tk.config().max_frequency_adjust_ppm} * 1000);
}

clock_quality timekeeper_clock::quality() const noexcept
{
    return m_tk.quality();
}

errc timekeeper_clock::set_frequency(frequency_offset f) noexcept
{
    return m_tk.set_frequency(f);
}

errc timekeeper_clock::step_realtime(nanoseconds delta) noexcept
{
    return m_tk.step_realtime(delta);
}

errc timekeeper_clock::set_tai_offset(int16_t tai_minus_utc_s) noexcept
{
    return m_tk.set_tai_offset(tai_minus_utc_s);
}

void timekeeper_clock::set_quality(const clock_quality& q) noexcept
{
    m_tk.set_quality(q);
}

} // namespace chronos::discipline
