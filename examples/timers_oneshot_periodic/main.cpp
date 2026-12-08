// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>
#include <chronos/timers/timer_queue.hpp>

#include <cstdio>

namespace
{

struct sink final : chronos::timers::timer_callback
{
    void on_timer(const chronos::timers::expiry_event&) noexcept override
    {
        ++fires;
    }
    unsigned fires{0};
};

} // namespace

int main()
{
    using namespace std::chrono_literals;
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("timers_oneshot_periodic: FAIL init\n");
        return 1;
    }
    sink cb;
    chronos::timers::static_timer_queue<4> q(lock);
    chronos::timers::timer_config cfg{};
    cfg.callback = &cb;
    cfg.policy = chronos::timers::periodic_policy::catch_up;
    cfg.max_catch_up = 16;
    const auto h = q.create(cfg);
    if (!h)
    {
        std::printf("timers_oneshot_periodic: FAIL create\n");
        return 1;
    }
    const auto now = tk.monotonic_now();
    if (q.arm_after(h.value(), now, 10ms, 5ms) != chronos::errc::ok)
    {
        std::printf("timers_oneshot_periodic: FAIL arm\n");
        return 1;
    }
    // Advance in small steps and dispatch so periodic expiries are observed.
    for (int i = 0; i < 6; ++i)
    {
        counter.advance(5'000); // 5 ms
        tk.update();
        (void)q.process_expired(tk.monotonic_now(), 16);
    }
    const bool ok = cb.fires >= 3;
    std::printf("timers_oneshot_periodic: fires=%u\n", cb.fires);
    std::printf("timers_oneshot_periodic: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
