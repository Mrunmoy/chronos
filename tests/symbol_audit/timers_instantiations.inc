// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Instantiations of the timers header templates for the allocation/exception/RTTI audit.
// basic_timer_queue itself is explicitly instantiated inside chronos::timers (audited through
// the archive); this file covers the header-only wrappers. Include it from the generated probe
// after template_instantiations.inc when chronos::timers_tickless is enabled.

#include "chronos/timers/tickless.hpp"
#include "chronos/timers/timer_queue.hpp"

namespace chronos_probe
{
struct timers_probe_deadline
{
    chronos::ticks value;
    bool clamped;
};

struct timers_probe_clock
{
    [[nodiscard]] timers_probe_deadline ticks_for(chronos::monotonic_time t) const noexcept
    {
        return {chronos::ticks{static_cast<unsigned long long>(t.time_since_epoch().count())},
                false};
    }
    [[nodiscard]] chronos::monotonic_time monotonic_now() const noexcept
    {
        return chronos::monotonic_time{};
    }
    [[nodiscard]] chronos::realtime_time to_realtime(chronos::monotonic_time t) const noexcept
    {
        return chronos::realtime_time{t.time_since_epoch()};
    }
    [[nodiscard]] unsigned realtime_generation() const noexcept
    {
        return 0U;
    }
};
} // namespace chronos_probe

template class chronos::timers::static_timer_queue<4>;
template class chronos::timers::static_timer_queue<4, chronos::timers::wheel_index>;
template class chronos::timers::tickless_programmer<chronos_probe::timers_probe_clock>;
template class chronos::timers::tickless_service<chronos::timers::timer_queue,
                                                 chronos_probe::timers_probe_clock>;
template chronos::errc
chronos::timers::sync_realtime<chronos::timers::timer_queue, chronos_probe::timers_probe_clock>(
    chronos::timers::timer_queue&, const chronos_probe::timers_probe_clock&, uint32_t) noexcept;
