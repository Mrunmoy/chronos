// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// std::chrono sleep coexists with Chronos monotonic domain.

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>

#include <chrono>
#include <cstdio>
#include <thread>

int main()
{
    using namespace std::chrono_literals;
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    (void)tk.init();
    const auto t0 = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(50ms);
    const auto dt = std::chrono::steady_clock::now() - t0;
    counter.advance(50'000);
    const auto mono = tk.monotonic_now().time_since_epoch().count();
    const bool ok = dt >= 50ms && mono == 50'000'000;
    std::printf("cpp_chrono_sleep: host_ms=%lld chronos_ns=%lld\n",
                static_cast<long long>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(dt).count()),
                static_cast<long long>(mono));
    std::printf("cpp_chrono_sleep: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
