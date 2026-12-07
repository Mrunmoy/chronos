// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/posix_clock.h"
#include "chronos/compat/registry.hpp"
#include "chronos/compat/timekeeper_clock.hpp"
#include "chronos/test/manual_counter.hpp"

#include "fakes.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cerrno>
#include <mutex>
#include <thread>
#include <vector>

namespace chronos::compat
{
namespace
{

constexpr int64_t k_s = 1'000'000'000;

// Readers call the C API continuously while one management thread registers, unregisters and
// replaces providers. Both providers outlive the readers (the documented quiescence rule), so
// every read must either fail with ENOSYS or return one of the two providers' exact values.
// This is also the ThreadSanitizer workload for the registry's publication protocol.
TEST(compat_concurrency, readers_race_provider_registration_and_replacement)
{
    test::fake_provider a;
    test::fake_provider b;
    a.set(clock_id::monotonic, 100 * k_s);
    b.set(clock_id::monotonic, 200 * k_s);

    std::atomic<bool> stop{false};
    std::atomic<uint64_t> bad{0};
    std::atomic<uint64_t> seen_a{0};
    std::atomic<uint64_t> seen_b{0};
    std::atomic<uint64_t> seen_none{0};

    std::vector<std::thread> readers;
    for (int r = 0; r < 3; ++r)
    {
        readers.emplace_back([&] {
            while (!stop.load(std::memory_order_relaxed))
            {
                timespec ts{};
                const int e = chronos_clock_gettime(CLOCK_MONOTONIC, &ts);
                if (e == ENOSYS)
                {
                    seen_none.fetch_add(1, std::memory_order_relaxed);
                }
                else if (e == 0 && ts.tv_sec == 100 && ts.tv_nsec == 0)
                {
                    seen_a.fetch_add(1, std::memory_order_relaxed);
                }
                else if (e == 0 && ts.tv_sec == 200 && ts.tv_nsec == 0)
                {
                    seen_b.fetch_add(1, std::memory_order_relaxed);
                }
                else
                {
                    bad.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    for (int i = 0; i < 20'000; ++i)
    {
        test::fake_provider& p = (i % 2 == 0) ? a : b;
        ASSERT_EQ(register_clock_provider(p), errc::ok);
        if (i % 3 == 0)
        {
            std::this_thread::yield();
        }
        ASSERT_EQ(unregister_clock_provider(p), errc::ok);
    }
    stop.store(true, std::memory_order_relaxed);
    for (auto& t : readers)
    {
        t.join();
    }
    EXPECT_EQ(bad.load(), 0U);
    EXPECT_GT(seen_none.load() + seen_a.load() + seen_b.load(), 0U);
    EXPECT_EQ(registered_clock_provider(), nullptr);
}

class std_lock final : public core::lock_interface
{
public:
    void lock() noexcept override
    {
        m_mutex.lock();
    }
    void unlock() noexcept override
    {
        m_mutex.unlock();
    }

private:
    std::mutex m_mutex;
};

// Hybrid mode: native chronos_* readers and clock_settime writers share one timekeeper while
// the counter advances and the timekeeper accumulates. Monotonic stays non-decreasing for
// every reader even though realtime is stepped back and forth.
TEST(compat_concurrency, monotonic_readers_unaffected_by_concurrent_settime)
{
    chronos::test::manual_counter counter(1'000'000'000, 64);
    std_lock lock;
    timekeeping::timekeeper_config cfg;
    cfg.max_update_interval = std::chrono::seconds{10};
    timekeeping::timekeeper tk(counter, lock, cfg);
    ASSERT_EQ(tk.init(), errc::ok);
    timekeeper_clock clock(tk);
    test::registration_guard g(&clock, &clock, nullptr);

    std::atomic<bool> stop{false};
    std::atomic<uint64_t> violations{0};
    std::vector<std::thread> threads;
    for (int r = 0; r < 2; ++r)
    {
        threads.emplace_back([&] {
            int64_t last = INT64_MIN;
            while (!stop.load(std::memory_order_relaxed))
            {
                timespec ts{};
                if (chronos_clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
                {
                    violations.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                const int64_t ns = static_cast<int64_t>(ts.tv_sec) * k_s + ts.tv_nsec;
                if (ns < last)
                {
                    violations.fetch_add(1, std::memory_order_relaxed);
                }
                last = ns;
            }
        });
    }
    threads.emplace_back([&] {
        for (int i = 0; i < 20'000 && !stop.load(std::memory_order_relaxed); ++i)
        {
            counter.advance(1'000);
            tk.update();
        }
    });
    for (int i = 0; i < 5'000; ++i)
    {
        const timespec ts{(i % 2 == 0) ? 2'000'000'000 : 1'000'000'000, 0};
        ASSERT_EQ(chronos_clock_settime(CLOCK_REALTIME, &ts), 0);
    }
    threads.back().join();
    threads.pop_back();
    stop.store(true, std::memory_order_relaxed);
    for (auto& t : threads)
    {
        t.join();
    }
    EXPECT_EQ(violations.load(), 0U);
}

} // namespace
} // namespace chronos::compat
