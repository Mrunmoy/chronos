// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/timekeeper_clock.hpp"

namespace chronos::compat
{

result<nanoseconds> timekeeper_clock::now(clock_id id) const noexcept
{
    return m_tk.now(id);
}

result<nanoseconds> timekeeper_clock::resolution(clock_id id) const noexcept
{
    if (static_cast<uint8_t>(id) >= k_clock_id_count)
    {
        return errc::invalid_argument;
    }
    const nanoseconds r = m_tk.resolution();
    return (r > nanoseconds::zero()) ? r : nanoseconds{1};
}

errc timekeeper_clock::set(clock_id id, nanoseconds since_epoch) noexcept
{
    if (id != clock_id::realtime)
    {
        return errc::not_supported;
    }
    return m_tk.set_realtime(realtime_time{since_epoch});
}

} // namespace chronos::compat
