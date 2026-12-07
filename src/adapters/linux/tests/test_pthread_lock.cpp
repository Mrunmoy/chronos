// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/linux/posix_clocksource.hpp"
#include "chronos/adapters/linux/pthread_lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

namespace chronos::adapters::linux_host
{
namespace
{

TEST(pthread_lock, serialises_writers)
{
    for (const bool pi : {false, true})
    {
        pthread_lock lock(pi);
        uint64_t counter = 0; // deliberately non-atomic: TSan flags any unserialised access
        std::array<std::thread, 4> threads;
        for (auto& t : threads)
        {
            t = std::thread([&] {
                for (int i = 0; i < 20'000; ++i)
                {
                    core::scoped_lock g(lock);
                    ++counter;
                }
            });
        }
        for (auto& t : threads)
        {
            t.join();
        }
        EXPECT_EQ(counter, 80'000U);
    }
}

TEST(pthread_lock, try_lock_reports_contention)
{
    pthread_lock lock;
    ASSERT_TRUE(lock.try_lock());
    std::thread other([&] { EXPECT_FALSE(lock.try_lock()); });
    other.join();
    lock.unlock();
}

TEST(pthread_lock, concurrent_readers_and_writers_on_a_real_timekeeper)
{
    const posix_clocksource cs;
    pthread_lock lock;
    timekeeping::timekeeper tk(cs, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    std::atomic<bool> stop{false};
    std::atomic<bool> backwards{false};
    std::array<std::thread, 2> readers;
    for (auto& r : readers)
    {
        r = std::thread([&] {
            int64_t last = 0;
            while (!stop.load(std::memory_order_relaxed))
            {
                const int64_t now = tk.monotonic_now().time_since_epoch().count();
                if (now < last)
                {
                    backwards.store(true);
                }
                last = now;
            }
        });
    }
    std::array<std::thread, 2> writers;
    for (size_t w = 0; w < writers.size(); ++w)
    {
        writers[w] = std::thread([&, w] {
            for (int i = 0; i < 5'000; ++i)
            {
                tk.update();
                const int32_t ppb = ((i % 2) == 0 ? 1 : -1) * static_cast<int32_t>(1000 * (w + 1));
                EXPECT_EQ(tk.set_frequency(frequency_offset::from_ppb(ppb)), errc::ok);
            }
        });
    }
    for (auto& w : writers)
    {
        w.join();
    }
    stop.store(true);
    for (auto& r : readers)
    {
        r.join();
    }
    EXPECT_FALSE(backwards.load());
}

} // namespace
} // namespace chronos::adapters::linux_host
