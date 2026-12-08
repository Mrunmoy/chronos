// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Minimal host example: simulated counter + timekeeper.

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

int main()
{
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("minimal_native: FAIL init\n");
        return 1;
    }
    counter.advance(1'000'000); // 1 s at 1 MHz
    const auto ns = tk.monotonic_now().time_since_epoch().count();
    const bool ok = ns == 1'000'000'000;
    std::printf("minimal_native: monotonic_ns=%lld\n", static_cast<long long>(ns));
    std::printf("minimal_native: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
