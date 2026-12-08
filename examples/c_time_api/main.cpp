// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Register a timekeeper and read via chronos::compat::now.

#include "example_counter.hpp"

#include <chronos/compat/clock_api.hpp>
#include <chronos/compat/registry.hpp>
#include <chronos/compat/timekeeper_clock.hpp>
#include <chronos/core/status.hpp>
#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

int main()
{
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("c_time_api: FAIL init\n");
        return 1;
    }
    chronos::compat::timekeeper_clock provider(tk);
    if (chronos::compat::register_clock_provider(provider) != chronos::errc::ok)
    {
        std::printf("c_time_api: FAIL register\n");
        return 1;
    }
    counter.advance(2'000'000);
    const auto n = chronos::compat::now(chronos::clock_id::monotonic);
    (void)chronos::compat::unregister_clock_provider(provider);
    const bool ok = n && n.value().count() == 2'000'000'000;
    std::printf("c_time_api: mono_ns=%lld\n",
                ok ? static_cast<long long>(n.value().count()) : -1LL);
    std::printf("c_time_api: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
