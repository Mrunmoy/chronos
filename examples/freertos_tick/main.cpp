// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Simulated FreeRTOS-style tick: advance counter, update timekeeper, dispatch timers.
// Full chronos::adapter_freertos requires FreeRTOS-Kernel (see src/adapters/freertos).

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>
#include <chronos/timers/timer_queue.hpp>

#include <cstdio>

namespace
{
struct sink final : chronos::timers::timer_callback
{
    void on_timer(const chronos::timers::expiry_event&) noexcept override { ++fires; }
    unsigned fires{0};
};
}

int main()
{
    using namespace std::chrono_literals;
    chronos::examples::sim_counter counter(1000, 32); // 1 kHz tick
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    (void)tk.init();
    sink cb;
    chronos::timers::static_timer_queue<4> q(lock);
    chronos::timers::timer_config cfg{};
    cfg.callback = &cb;
    const auto h = q.create(cfg);
    (void)q.arm_after(h.value(), tk.monotonic_now(), 10ms, 0ns);
    for (int i = 0; i < 15; ++i)
    {
        counter.advance(1); // one tick
        tk.update();
        (void)q.process_expired(tk.monotonic_now(), 4);
    }
    const bool ok = cb.fires == 1;
    std::printf("freertos_tick: fires=%u mono_ns=%lld\n", cb.fires,
                static_cast<long long>(tk.monotonic_now().time_since_epoch().count()));
    std::printf("freertos_tick: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
