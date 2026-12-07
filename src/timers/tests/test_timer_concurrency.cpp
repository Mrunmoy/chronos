// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Real-thread races between a dispatcher and owners that arm, cancel and destroy timers. These
// are the ThreadSanitizer workload; CHRONOS_TIMERS_STRESS_SCALE lengthens them.

#include "chronos/timers/timer_queue.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace chronos::timers
{
namespace
{

uint64_t stress_scale()
{
    const char* s = std::getenv("CHRONOS_TIMERS_STRESS_SCALE");
    const long v = (s != nullptr) ? std::strtol(s, nullptr, 10) : 1;
    return v > 0 ? static_cast<uint64_t>(v) : 1U;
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

monotonic_time at(int64_t ns)
{
    return monotonic_time{nanoseconds{ns}};
}

// Each arming is either delivered exactly once or reported prevented by cancel(), never both
// and never neither.
template <typename Index>
void run_cancel_expire_race(uint64_t armings_per_owner)
{
    constexpr int k_owners = 3;
    std_lock lock;
    std::vector<timer_slot<Index>> storage(16);
    basic_timer_queue<Index> q(std::span<timer_slot<Index>>(storage), lock);
    std::atomic<int64_t> now{0};
    std::atomic<bool> stop{false};

    struct owner_log
    {
        std::mutex m;
        std::multiset<uint32_t> delivered; // arm epochs seen by the callback
    };
    std::vector<owner_log> logs(k_owners);

    struct cb_t final : timer_callback
    {
        owner_log* log{nullptr};
        void on_timer(const expiry_event& e) noexcept override
        {
            std::lock_guard g(log->m);
            log->delivered.insert(e.arm_epoch);
        }
    };
    std::vector<cb_t> cbs(k_owners);

    std::thread dispatcher(
        [&]
        {
            while (!stop.load(std::memory_order_acquire))
            {
                const int64_t t = now.fetch_add(7, std::memory_order_acq_rel) + 7;
                const auto r = q.process_expired(at(t), 8);
                EXPECT_EQ(r.status, errc::ok);
            }
        });

    std::vector<std::vector<std::pair<uint32_t, bool>>> armings(k_owners);
    std::vector<std::thread> owners;
    for (int o = 0; o < k_owners; ++o)
    {
        owners.emplace_back(
            [&, o]
            {
                cbs[static_cast<std::size_t>(o)].log = &logs[static_cast<std::size_t>(o)];
                const auto h = q.create(
                    {&cbs[static_cast<std::size_t>(o)], nullptr, periodic_policy::skip, 0});
                ASSERT_TRUE(h.has_value());
                std::mt19937_64 rng(static_cast<uint64_t>(o) + 11U);
                for (uint64_t i = 0; i < armings_per_owner; ++i)
                {
                    const int64_t base = now.load(std::memory_order_acquire);
                    ASSERT_EQ(q.arm_at(h.value(), at(base + static_cast<int64_t>(rng() % 40))),
                              errc::ok);
                    const uint32_t epoch = q.status(h.value()).value().arm_epoch;
                    for (uint64_t spin = rng() % 50; spin > 0; --spin)
                    {
                        std::this_thread::yield();
                    }
                    const auto c = q.cancel(h.value());
                    ASSERT_TRUE(c.has_value());
                    armings[static_cast<std::size_t>(o)].emplace_back(epoch, c.value().was_pending);
                }
                // Wait for any in-flight callback before tearing down the callback object.
                for (;;)
                {
                    const auto c = q.cancel(h.value());
                    if (!c.value().was_pending && !c.value().callback_active)
                    {
                        break;
                    }
                    std::this_thread::yield();
                }
                ASSERT_TRUE(q.destroy(h.value()).has_value());
            });
    }
    for (auto& t : owners)
    {
        t.join();
    }
    stop.store(true, std::memory_order_release);
    dispatcher.join();

    uint64_t delivered_total = 0;
    uint64_t prevented_total = 0;
    for (int o = 0; o < k_owners; ++o)
    {
        const auto& log = logs[static_cast<std::size_t>(o)];
        for (const auto& [epoch, prevented] : armings[static_cast<std::size_t>(o)])
        {
            const auto n = log.delivered.count(epoch);
            ASSERT_EQ(n + (prevented ? 1U : 0U), 1U) << "owner " << o << " epoch " << epoch;
            delivered_total += n;
            prevented_total += prevented ? 1U : 0U;
        }
    }
    EXPECT_EQ(delivered_total + prevented_total, armings_per_owner * k_owners);
    const auto s = q.stats();
    EXPECT_EQ(s.allocated, 0U);
    EXPECT_EQ(s.armed, 0U);
}

// Owners retire timers whose periodic callbacks re-arm themselves; after the documented
// retirement loop the callback context must never be touched again.
template <typename Index>
void run_callback_lifetime_race(uint64_t rounds)
{
    constexpr int k_owners = 3;
    std_lock lock;
    std::vector<timer_slot<Index>> storage(8); // fewer slots than owners * 3: exhaustion races
    basic_timer_queue<Index> q(std::span<timer_slot<Index>>(storage), lock);
    std::atomic<int64_t> now{0};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> violations{0};
    std::atomic<uint64_t> callbacks{0};

    struct payload
    {
        std::atomic<bool> alive{false};
        std::atomic<uint32_t> index{0};
        std::atomic<uint32_t> generation{0};
    };

    struct cb_t final : timer_callback
    {
        basic_timer_queue<Index>* q{nullptr};
        std::atomic<uint64_t>* violations{nullptr};
        std::atomic<uint64_t>* count{nullptr};
        void on_timer(const expiry_event& e) noexcept override
        {
            auto* p = static_cast<payload*>(e.context);
            if (!p->alive.load(std::memory_order_acquire) ||
                p->index.load(std::memory_order_acquire) != e.handle.index ||
                p->generation.load(std::memory_order_acquire) != e.handle.generation)
            {
                violations->fetch_add(1, std::memory_order_relaxed);
            }
            count->fetch_add(1, std::memory_order_relaxed);
            if ((e.deadline.time_since_epoch().count() & 1) == 0)
            {
                // Self re-arm (may race with the owner's cancel; result ignored on purpose:
                // the handle can be stale once the owner destroyed it).
                const errc r = q->arm_at(e.handle, e.now + nanoseconds{3});
                if (r != errc::ok && r != errc::stale)
                {
                    violations->fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
    };
    cb_t cb;
    cb.q = &q;
    cb.violations = &violations;
    cb.count = &callbacks;

    std::thread dispatcher(
        [&]
        {
            while (!stop.load(std::memory_order_acquire))
            {
                const int64_t t = now.fetch_add(5, std::memory_order_acq_rel) + 5;
                const auto r = q.process_expired(at(t), 16);
                EXPECT_EQ(r.status, errc::ok);
            }
        });

    std::vector<std::thread> owners;
    for (int o = 0; o < k_owners; ++o)
    {
        owners.emplace_back(
            [&, o]
            {
                std::mt19937_64 rng(static_cast<uint64_t>(o) + 101U);
                std::vector<payload> pay(3);
                for (uint64_t r = 0; r < rounds; ++r)
                {
                    payload& p = pay[r % pay.size()];
                    const auto h = q.create({&cb, &p, periodic_policy::catch_up, 2});
                    if (!h.has_value())
                    {
                        ASSERT_EQ(h.error(), errc::no_resources);
                        std::this_thread::yield();
                        continue;
                    }
                    p.index.store(h.value().index, std::memory_order_release);
                    p.generation.store(h.value().generation, std::memory_order_release);
                    p.alive.store(true, std::memory_order_release);
                    const int64_t base = now.load(std::memory_order_acquire);
                    const auto period = static_cast<int64_t>(rng() % 4);
                    ASSERT_EQ(q.arm_at(h.value(), at(base + static_cast<int64_t>(rng() % 30)),
                                       nanoseconds{period}),
                              errc::ok);
                    for (uint64_t spin = rng() % 60; spin > 0; --spin)
                    {
                        std::this_thread::yield();
                    }
                    for (;;)
                    {
                        const auto c = q.cancel(h.value());
                        ASSERT_TRUE(c.has_value());
                        if (!c.value().was_pending && !c.value().callback_active)
                        {
                            break;
                        }
                        std::this_thread::yield();
                    }
                    p.alive.store(false, std::memory_order_release);
                    ASSERT_TRUE(q.destroy(h.value()).has_value());
                }
            });
    }
    for (auto& t : owners)
    {
        t.join();
    }
    stop.store(true, std::memory_order_release);
    dispatcher.join();
    EXPECT_EQ(violations.load(), 0U);
    EXPECT_GT(callbacks.load(), 0U);
    const auto s = q.stats();
    EXPECT_EQ(s.allocated, 0U);
    EXPECT_EQ(s.armed, 0U);
}

template <typename Index>
class timer_concurrency : public ::testing::Test
{
};

using index_types = ::testing::Types<heap_index, wheel_index>;
TYPED_TEST_SUITE(timer_concurrency, index_types);

TYPED_TEST(timer_concurrency, each_arming_is_delivered_or_prevented_exactly_once)
{
    run_cancel_expire_race<TypeParam>(4000 * stress_scale());
}

TYPED_TEST(timer_concurrency, retired_callback_context_is_never_touched)
{
    run_callback_lifetime_race<TypeParam>(3000 * stress_scale());
}

} // namespace
} // namespace chronos::timers
