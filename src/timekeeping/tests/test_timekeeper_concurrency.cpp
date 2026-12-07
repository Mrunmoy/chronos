// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/timekeeping/timekeeper.hpp"

#include "chronos/test/manual_counter.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

namespace chronos::timekeeping
{
namespace
{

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

// Readers on several threads race a writer that accumulates, adjusts frequency and steps
// realtime while another thread advances the counter. Each reader's monotonic and raw
// sequences must be non-decreasing; the run is also the ThreadSanitizer workload.
TEST(timekeeper_concurrency, readers_see_non_decreasing_monotonic_under_writer_churn)
{
    test::manual_counter counter(100'000'000, 64);
    std_lock lock;
    timekeeper_config cfg;
    cfg.max_update_interval = std::chrono::seconds{10};
    timekeeper tk(counter, lock, cfg);
    ASSERT_EQ(tk.init(), errc::ok);

    std::atomic<bool> stop{false};
    std::atomic<uint64_t> violations{0};
    std::atomic<uint64_t> reads{0};

    std::vector<std::thread> readers;
    for (int r = 0; r < 3; ++r)
    {
        readers.emplace_back([&] {
            int64_t last_mono = INT64_MIN;
            int64_t last_raw = INT64_MIN;
            while (!stop.load(std::memory_order_relaxed))
            {
                const int64_t m = tk.monotonic_now().time_since_epoch().count();
                const int64_t w = tk.raw_monotonic_now().time_since_epoch().count();
                if (m < last_mono || w < last_raw)
                {
                    violations.fetch_add(1, std::memory_order_relaxed);
                }
                last_mono = m;
                last_raw = w;
                reads.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    std::thread ticker([&] {
        while (!stop.load(std::memory_order_relaxed))
        {
            counter.advance(997);
        }
    });

    std::mt19937_64 rng(3);
    // Churn for a fixed minimum, then until readers have overlapped enough writes; bounded so a
    // starved reader fails the reads expectation instead of hanging (no throughput assertion).
    for (int i = 0; i < 50'000 || (reads.load(std::memory_order_relaxed) < 1000U && i < 5'000'000);
         ++i)
    {
        tk.update();
        const int64_t ppb = static_cast<int64_t>(rng() % 1'000'001U) - 500'000;
        ASSERT_EQ(tk.set_frequency(frequency_offset::from_ppb(ppb)), errc::ok);
        if ((i % 100) == 0)
        {
            ASSERT_EQ(tk.step_realtime(std::chrono::milliseconds{(i % 3) - 1}), errc::ok);
        }
    }
    stop.store(true);
    ticker.join();
    for (std::thread& t : readers)
    {
        t.join();
    }
    EXPECT_EQ(violations.load(), 0U);
    EXPECT_GE(reads.load(), 1000U);
}

} // namespace
} // namespace chronos::timekeeping
