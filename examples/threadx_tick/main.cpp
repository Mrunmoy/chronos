// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Same tick pattern as freertos_tick; ThreadX adapter is under src/adapters/threadx.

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
    chronos::examples::sim_counter counter(100, 32); // 100 Hz
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    (void)tk.init();
    sink cb;
    chronos::timers::static_timer_queue<4> q(lock);
    chronos::timers::timer_config cfg{&cb};
    const auto h = q.create(cfg);
    (void)q.arm_after(h.value(), tk.monotonic_now(), 50ms, 0ns);
    for (int i = 0; i < 10; ++i)
    {
        counter.advance(1);
        tk.update();
        (void)q.process_expired(tk.monotonic_now(), 4);
    }
    const bool ok = cb.fires == 1;
    std::printf("threadx_tick: fires=%u\n", cb.fires);
    std::printf("threadx_tick: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
