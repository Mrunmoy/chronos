// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Monotonic vs realtime domains on one clocksource.

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

int main()
{
    using namespace std::chrono_literals;
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("clock_domains: FAIL init\n");
        return 1;
    }
    const chronos::realtime_time epoch{chronos::nanoseconds{1'700'000'000'000'000'000LL}};
    if (tk.set_realtime(epoch) != chronos::errc::ok)
    {
        std::printf("clock_domains: FAIL set_realtime\n");
        return 1;
    }
    counter.advance(5'000'000); // 5 s
    const auto mono = tk.monotonic_now().time_since_epoch().count();
    const auto real = tk.realtime_now().time_since_epoch().count();
    const bool ok = mono == 5'000'000'000 &&
                    real == epoch.time_since_epoch().count() + 5'000'000'000;
    std::printf("clock_domains: mono=%lld real=%lld\n", static_cast<long long>(mono),
                static_cast<long long>(real));
    std::printf("clock_domains: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
