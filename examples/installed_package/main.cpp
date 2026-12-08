// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// In-tree twin of tools/package_consumer (find_package path is CI-tested separately).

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
        std::printf("installed_package: FAIL init\n");
        return 1;
    }
    counter.advance(2'500'000);
    chronos::timers::static_timer_queue<2> q(lock);
    const auto rc = chronos::timers::sync_realtime(q, tk);
    const bool ok = tk.monotonic_now().time_since_epoch().count() == 2'500'000'000 &&
                    rc == chronos::errc::ok;
    std::printf("installed_package: mono=%lld sync=%d\n",
                static_cast<long long>(tk.monotonic_now().time_since_epoch().count()),
                static_cast<int>(rc));
    std::printf("installed_package: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
