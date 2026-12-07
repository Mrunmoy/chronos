// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/linux/posix_clocksource.hpp"
#include "chronos/adapters/linux/pthread_lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <gtest/gtest.h>

#include <time.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

namespace chronos::adapters::linux_host
{
namespace
{

uint64_t kernel_ns(clockid_t id)
{
    timespec ts{};
    EXPECT_EQ(clock_gettime(id, &ts), 0);
    return (static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000U) + static_cast<uint64_t>(ts.tv_nsec);
}

TEST(posix_clocksource, describes_a_nanosecond_counter)
{
    const posix_clocksource raw;
    ASSERT_TRUE(raw.valid());
    EXPECT_EQ(raw.info().frequency_hz, 1'000'000'000U);
    EXPECT_EQ(raw.info().width_bits, 64U);
    EXPECT_FALSE(clocksource::has_flag(raw.info().flags, clocksource::clocksource_flags::per_cpu));
    EXPECT_FALSE(clocksource::has_flag(raw.info().flags, clocksource::clocksource_flags::frequency_may_change));
    EXPECT_EQ(raw.info().max_observation_interval(), nanoseconds::max());
    EXPECT_GE(raw.info().read_latency.count(), 0);

    const posix_clocksource boot(posix_clock::boottime);
    EXPECT_TRUE(clocksource::has_flag(boot.info().flags, clocksource::clocksource_flags::continues_in_suspend));
    const posix_clocksource mono(posix_clock::monotonic);
    EXPECT_TRUE(clocksource::has_flag(mono.info().flags, clocksource::clocksource_flags::frequency_may_change));
}

TEST(posix_clocksource, brackets_the_kernel_clock)
{
    const std::array<std::pair<posix_clock, clockid_t>, 3> clocks{{
        {posix_clock::monotonic_raw, CLOCK_MONOTONIC_RAW},
        {posix_clock::monotonic, CLOCK_MONOTONIC},
        {posix_clock::boottime, CLOCK_BOOTTIME},
    }};
    for (const auto& [which, id] : clocks)
    {
        const posix_clocksource cs(which);
        const uint64_t before = kernel_ns(id);
        const uint64_t mid = cs.read();
        const uint64_t after = kernel_ns(id);
        EXPECT_LE(before, mid);
        EXPECT_LE(mid, after);
    }
}

TEST(posix_clocksource, never_decreases_across_threads)
{
    const posix_clocksource cs;
    std::atomic<bool> failed{false};
    std::array<std::thread, 4> threads;
    for (auto& t : threads)
    {
        t = std::thread([&] {
            uint64_t last = cs.read();
            for (int i = 0; i < 100'000; ++i)
            {
                const uint64_t now = cs.read();
                if (now < last)
                {
                    failed.store(true, std::memory_order_relaxed);
                }
                last = now;
            }
        });
    }
    for (auto& t : threads)
    {
        t.join();
    }
    EXPECT_FALSE(failed.load());
}

TEST(posix_clocksource, drives_a_timekeeper_in_step_with_the_kernel)
{
    const posix_clocksource cs;
    pthread_lock lock;
    timekeeping::timekeeper tk(cs, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    const uint64_t k_before = kernel_ns(CLOCK_MONOTONIC_RAW);
    const int64_t m0 = tk.raw_monotonic_now().time_since_epoch().count();
    const uint64_t k0 = kernel_ns(CLOCK_MONOTONIC_RAW);
    // Busy loop for ~2 ms of real time with periodic updates.
    while (kernel_ns(CLOCK_MONOTONIC_RAW) - k0 < 2'000'000U)
    {
        tk.update();
    }
    const int64_t m1 = tk.raw_monotonic_now().time_since_epoch().count();
    const uint64_t k1 = kernel_ns(CLOCK_MONOTONIC_RAW);
    const auto kernel_elapsed = static_cast<int64_t>(k1 - k_before);
    // Reads are ordered k_before <= m0 <= k0 and k0 + 2 ms <= m1 <= k1, so Chronos' elapsed time
    // is at least 2 ms and at most the outer kernel bracket.
    EXPECT_GE(m1 - m0, 2'000'000);
    EXPECT_LE(m1 - m0, kernel_elapsed);
}

} // namespace
} // namespace chronos::adapters::linux_host
