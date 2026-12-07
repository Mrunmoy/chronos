// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Chronos on Zephyr native_sim: cycle clocksource + k_timer clockevent + timekeeper update.

#include "chronos/adapters/zephyr/cycle_clocksource.hpp"
#include "chronos/adapters/zephyr/k_timer_clockevent.hpp"
#include "chronos/adapters/zephyr/zephyr_lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <atomic>
#include <cstdint>

namespace
{

using chronos::adapters::zephyr_rtos::cycle_clocksource;
using chronos::adapters::zephyr_rtos::irq_lock_guard;
using chronos::adapters::zephyr_rtos::k_timer_clockevent;

std::atomic<uint32_t> g_fires{0};

struct recorder final : chronos::clockevent::clockevent_handler
{
    void on_clockevent(chronos::ticks now) noexcept override
    {
        last = now.value;
        g_fires.fetch_add(1, std::memory_order_relaxed);
    }
    uint64_t last{0};
};

[[nodiscard]] bool check_clocksource(cycle_clocksource& cs)
{
    const uint64_t a = cs.read();
    k_busy_wait(1000); // 1 ms
    const uint64_t b = cs.read();
    if (b <= a)
    {
        printk("FAIL: cycle counter did not advance (%llu -> %llu)\n",
               static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
        return false;
    }
    if (cs.info().frequency_hz == 0U)
    {
        printk("FAIL: zero clocksource frequency\n");
        return false;
    }
    return true;
}

[[nodiscard]] bool check_timekeeper(cycle_clocksource& cs, irq_lock_guard& lock)
{
    chronos::timekeeping::timekeeper tk(cs, lock);
    if (tk.init() != chronos::errc::ok)
    {
        printk("FAIL: timekeeper init\n");
        return false;
    }
    const auto m0 = tk.monotonic_now();
    k_busy_wait(2000);
    (void)tk.update();
    const auto m1 = tk.monotonic_now();
    if (m1 <= m0)
    {
        printk("FAIL: monotonic did not advance\n");
        return false;
    }
    return true;
}

[[nodiscard]] bool check_clockevent(cycle_clocksource& cs)
{
    k_timer_clockevent ce(cs);
    recorder rec;
    ce.set_handler(&rec);
    const uint64_t now = cs.read();
    const uint64_t deadline = now + cs.info().frequency_hz / 100U; // ~10 ms
    if (ce.program(chronos::ticks{deadline}) != chronos::errc::ok)
    {
        printk("FAIL: clockevent program\n");
        return false;
    }
    // Wait up to 100 ms of simulated time for the expiry.
    for (int i = 0; i < 100 && g_fires.load() == 0U; ++i)
    {
        k_msleep(1);
    }
    if (g_fires.load() == 0U)
    {
        printk("FAIL: clockevent did not fire\n");
        return false;
    }
    if (rec.last < deadline)
    {
        printk("FAIL: clockevent fired early (%llu < %llu)\n",
               static_cast<unsigned long long>(rec.last),
               static_cast<unsigned long long>(deadline));
        return false;
    }
    return true;
}

} // namespace

int main()
{
    cycle_clocksource cs;
    irq_lock_guard lock;

    if (!check_clocksource(cs) || !check_timekeeper(cs, lock) || !check_clockevent(cs))
    {
        printk("CHRONOS-ZEPHYR FAIL\n");
        return 1;
    }
    printk("CHRONOS-ZEPHYR PASS\n");
    return 0;
}
