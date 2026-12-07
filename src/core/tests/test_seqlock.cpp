// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/seqlock.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

namespace chronos::core
{
namespace
{

struct payload
{
    uint64_t a;
    uint64_t b;
    uint32_t c;
    uint64_t d;
};

TEST(seqlock, single_thread_round_trip)
{
    seqlock<payload> s;
    EXPECT_EQ(s.sequence(), 0U);
    s.write(payload{1, 2, 3, 4});
    EXPECT_EQ(s.sequence(), 2U);
    const payload p = s.read();
    EXPECT_EQ(p.a, 1U);
    EXPECT_EQ(p.d, 4U);
    payload q{};
    EXPECT_TRUE(s.try_read(q, 1));
    EXPECT_EQ(q.c, 3U);
}

// Readers must never observe a torn payload while a writer publishes continuously.
TEST(seqlock, concurrent_readers_never_observe_torn_state)
{
    seqlock<payload> s(payload{0, 0, 0, 0});
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> torn{0};
    std::atomic<uint64_t> reads{0};

    std::vector<std::thread> readers;
    for (int r = 0; r < 3; ++r)
    {
        readers.emplace_back([&] {
            uint64_t last = 0;
            while (!stop.load(std::memory_order_relaxed))
            {
                const payload p = s.read();
                if (p.a != p.b || p.b != p.d || static_cast<uint32_t>(p.a) != p.c || p.a < last)
                {
                    torn.fetch_add(1, std::memory_order_relaxed);
                }
                last = p.a;
                reads.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (uint64_t i = 1; i <= 200'000; ++i)
    {
        s.write(payload{i, i, static_cast<uint32_t>(i), i});
    }
    stop.store(true);
    for (std::thread& t : readers)
    {
        t.join();
    }
    EXPECT_EQ(torn.load(), 0U);
    EXPECT_GT(reads.load(), 0U);
}

} // namespace
} // namespace chronos::core
