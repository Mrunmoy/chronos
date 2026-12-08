// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Simulated hardware clocksource: width, flags, max_observation_interval.

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

int main()
{
    chronos::examples::sim_counter counter(32'768, 16); // RTC-like
    const auto& info = counter.info();
    const auto max_obs = info.max_observation_interval();
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("hw_clocksource_sim: FAIL init\n");
        return 1;
    }
    counter.advance(32'768);
    const auto ns = tk.monotonic_now().time_since_epoch().count();
    const bool ok = info.frequency_hz == 32'768 && info.width_bits == 16 &&
                    max_obs.count() > 0 && ns == 1'000'000'000;
    std::printf("hw_clocksource_sim: freq=%llu width=%u max_obs_ns=%lld mono=%lld\n",
                static_cast<unsigned long long>(info.frequency_hz), info.width_bits,
                static_cast<long long>(max_obs.count()), static_cast<long long>(ns));
    std::printf("hw_clocksource_sim: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
