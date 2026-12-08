// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>
#include <chronos/timers/tickless.hpp>
#include <chronos/timers/timer_queue.hpp>

#include <cstdio>

int main()
{
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("tickless: FAIL init\n");
        return 1;
    }
    if (tk.set_realtime(chronos::realtime_time{chronos::nanoseconds{1'700'000'000'000'000'000LL}}) !=
        chronos::errc::ok)
    {
        std::printf("tickless: FAIL set_realtime\n");
        return 1;
    }
    chronos::timers::static_timer_queue<2> q(lock);
    const auto rc = chronos::timers::sync_realtime(q, tk);
    const bool ok = rc == chronos::errc::ok;
    std::printf("tickless: sync_realtime=%d\n", static_cast<int>(rc));
    std::printf("tickless: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
