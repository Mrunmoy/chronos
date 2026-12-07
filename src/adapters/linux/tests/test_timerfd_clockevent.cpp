// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Real-timer tests: every wait is bounded (at most a few hundred milliseconds in total).

#include "chronos/adapters/linux/posix_clocksource.hpp"
#include "chronos/adapters/linux/pthread_lock.hpp"
#include "chronos/adapters/linux/timerfd_clockevent.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace chronos::adapters::linux_host
{
namespace
{

constexpr milliseconds k_wait{500};

class recorder final : public clockevent::clockevent_handler
{
public:
    void on_clockevent(ticks now) noexcept override
    {
        fired.push_back(now.value);
        if (rearm_count > 0 && device != nullptr)
        {
            --rearm_count;
            EXPECT_EQ(device->program(ticks{now.value + rearm_delta}), errc::ok);
        }
        if (remove_on_fire && device != nullptr)
        {
            device->set_handler(nullptr);
        }
    }

    std::vector<uint64_t> fired;
    clockevent::clockevent_device* device{nullptr};
    int rearm_count{0};
    uint64_t rearm_delta{0};
    bool remove_on_fire{false};
};

class timerfd_test : public ::testing::TestWithParam<posix_clock>
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(dev.open(), errc::ok);
        dev.set_handler(&rec);
        rec.device = &dev;
    }

    posix_clocksource cs{GetParam()};
    timerfd_clockevent dev{cs};
    recorder rec;
};

TEST_P(timerfd_test, past_deadline_fires_immediately)
{
    const uint64_t now = cs.read();
    ASSERT_EQ(dev.program(ticks{now - 1'000'000U}), errc::ok);
    EXPECT_EQ(dev.wait(k_wait), errc::ok);
    ASSERT_EQ(rec.fired.size(), 1U);
    EXPECT_GE(rec.fired[0], now);
    EXPECT_FALSE(dev.armed());
}

TEST_P(timerfd_test, never_fires_before_the_paired_clock_deadline)
{
    for (int i = 0; i < 5; ++i)
    {
        const uint64_t deadline = cs.read() + 2'000'000U; // 2 ms
        ASSERT_EQ(dev.program(ticks{deadline}), errc::ok);
        errc e = errc::timeout;
        for (int spins = 0; spins < 10 && e != errc::ok; ++spins)
        {
            e = dev.wait(k_wait); // an early kernel expiry re-arms and returns timeout
        }
        ASSERT_EQ(e, errc::ok);
        ASSERT_EQ(rec.fired.size(), static_cast<size_t>(i + 1));
        EXPECT_GE(rec.fired.back(), deadline);
        EXPECT_GE(cs.read(), deadline);
    }
}

TEST_P(timerfd_test, cancel_prevents_expiry)
{
    ASSERT_EQ(dev.program(ticks{cs.read() + 1'000'000U}), errc::ok);
    dev.cancel();
    EXPECT_EQ(dev.wait(milliseconds{20}), errc::timeout);
    EXPECT_TRUE(rec.fired.empty());
    // A cancelled past deadline (already pending in the fd) is dropped too.
    ASSERT_EQ(dev.program(ticks{0}), errc::ok);
    dev.cancel();
    EXPECT_EQ(dev.wait(milliseconds{20}), errc::timeout);
    EXPECT_TRUE(rec.fired.empty());
}

TEST_P(timerfd_test, handler_can_rearm_periodically)
{
    rec.rearm_count = 4;
    rec.rearm_delta = 1'000'000U;
    ASSERT_EQ(dev.program(ticks{cs.read() + 1'000'000U}), errc::ok);
    for (int i = 0; i < 20 && rec.fired.size() < 5U; ++i)
    {
        EXPECT_NE(dev.wait(k_wait), errc::unavailable);
    }
    ASSERT_EQ(rec.fired.size(), 5U);
    for (size_t i = 1; i < rec.fired.size(); ++i)
    {
        EXPECT_GE(rec.fired[i] - rec.fired[i - 1], 1'000'000U);
    }
}

TEST_P(timerfd_test, removed_handler_is_not_called)
{
    rec.remove_on_fire = true;
    ASSERT_EQ(dev.program(ticks{0}), errc::ok);
    EXPECT_EQ(dev.wait(k_wait), errc::ok);
    ASSERT_EQ(dev.program(ticks{0}), errc::ok);
    EXPECT_EQ(dev.wait(k_wait), errc::ok); // expiry consumed, nobody called
    EXPECT_EQ(rec.fired.size(), 1U);
    EXPECT_EQ(dev.stats().fires, 2U);
}

// CHR-CE-004 across threads: only set_handler races with the dispatch thread; program/wait stay
// single-threaded. After set_handler(nullptr) returns, the old handler must not run again.
TEST_P(timerfd_test, concurrent_handler_removal_never_calls_after_clear_returns)
{
    std::atomic<bool> stop{false};
    std::atomic<int> state{0}; // 0 = need arm, 1 = armed, 2 = cleared this round
    std::atomic<uint64_t> calls{0};

    class counting_handler final : public clockevent::clockevent_handler
    {
    public:
        explicit counting_handler(std::atomic<uint64_t>& c) noexcept
            : m_calls(c)
        {
        }
        void on_clockevent(ticks) noexcept override
        {
            m_calls.fetch_add(1, std::memory_order_relaxed);
        }

    private:
        std::atomic<uint64_t>& m_calls;
    } handler{calls};

    std::thread dispatcher([&] {
        while (!stop.load(std::memory_order_acquire))
        {
            while (!stop.load(std::memory_order_acquire) &&
                   state.load(std::memory_order_acquire) != 0)
            {
                std::this_thread::yield();
            }
            if (stop.load(std::memory_order_acquire))
            {
                break;
            }
            // Own program/wait on this thread only.
            dev.set_handler(&handler);
            if (dev.program(ticks{cs.read() + 500'000U}) != errc::ok) // ~0.5 ms
            {
                continue;
            }
            state.store(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire) &&
                   state.load(std::memory_order_acquire) == 1)
            {
                (void)dev.wait(milliseconds{1});
            }
            (void)dev.wait(milliseconds{3}); // drain after clear
            state.store(0, std::memory_order_release);
        }
    });

    for (int i = 0; i < 100; ++i)
    {
        while (!stop.load(std::memory_order_acquire) &&
               state.load(std::memory_order_acquire) != 1)
        {
            std::this_thread::yield();
        }
        if (stop.load(std::memory_order_acquire))
        {
            break;
        }
        dev.set_handler(nullptr); // cross-thread clear
        const uint64_t snapshot = calls.load(std::memory_order_acquire);
        // Hold state==1 until the check finishes so the dispatcher does not re-arm yet.
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
        EXPECT_EQ(calls.load(std::memory_order_acquire), snapshot)
            << "handler ran after set_handler(nullptr) returned (round " << i << ')';
        state.store(2, std::memory_order_release); // allow dispatcher to drain and re-arm
    }

    stop.store(true, std::memory_order_release);
    state.store(2, std::memory_order_release); // unblock dispatcher if waiting in state 1
    dispatcher.join();
}

TEST_P(timerfd_test, rejects_far_deadlines_and_closed_device)
{
    EXPECT_EQ(dev.program(ticks{cs.read() + (uint64_t{1} << 63U)}), errc::out_of_range);
    dev.close();
    EXPECT_EQ(dev.program(ticks{0}), errc::unavailable);
    EXPECT_EQ(dev.wait(milliseconds{1}), errc::unavailable);
}

INSTANTIATE_TEST_SUITE_P(clocks, timerfd_test,
                         ::testing::Values(posix_clock::monotonic_raw, posix_clock::monotonic,
                                           posix_clock::boottime),
                         [](const auto& param_info) {
                             switch (param_info.param)
                             {
                             case posix_clock::monotonic:
                                 return std::string("monotonic");
                             case posix_clock::boottime:
                                 return std::string("boottime");
                             default:
                                 return std::string("monotonic_raw");
                             }
                         });

// Tickless-style integration: the clockevent drives timekeeper::update() at the deadline the
// timekeeper computes for itself.
class updater final : public clockevent::clockevent_handler
{
public:
    updater(timekeeping::timekeeper& tk, timerfd_clockevent& dev)
        : m_tk(tk)
        , m_dev(dev)
    {
    }
    void on_clockevent(ticks) noexcept override
    {
        m_tk.update();
        ++updates;
        const auto next = m_tk.ticks_for(m_tk.monotonic_now() + milliseconds{2});
        EXPECT_EQ(m_dev.program(next.value), errc::ok);
    }
    int updates{0};

private:
    timekeeping::timekeeper& m_tk;
    timerfd_clockevent& m_dev;
};

TEST(timerfd_clockevent, drives_timekeeper_updates)
{
    const posix_clocksource cs;
    pthread_lock lock;
    timekeeping::timekeeper tk(cs, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    timerfd_clockevent dev(cs);
    ASSERT_EQ(dev.open(), errc::ok);
    updater u(tk, dev);
    dev.set_handler(&u);
    ASSERT_EQ(dev.program(tk.ticks_for(tk.monotonic_now() + milliseconds{2}).value), errc::ok);
    for (int i = 0; i < 100 && u.updates < 10; ++i)
    {
        EXPECT_NE(dev.wait(k_wait), errc::unavailable);
    }
    EXPECT_EQ(u.updates, 10);
    EXPECT_GE(tk.stats().updates, 10U);
    EXPECT_EQ(tk.stats().late_updates, 0U);
}

} // namespace
} // namespace chronos::adapters::linux_host
