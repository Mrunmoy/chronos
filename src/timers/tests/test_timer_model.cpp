// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Randomised differential test: every queue operation is mirrored on a straightforward
// reference model (std::map ordered by (deadline, enqueue sequence), periodic arithmetic in
// 128-bit) and every observable result is compared. CHRONOS_TIMERS_STRESS_SCALE multiplies the
// operation count (the "stress" ctest entry sets it).

#include "chronos/timers/timer_queue.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <utility>
#include <vector>

namespace chronos::timers
{
namespace
{

__extension__ typedef __int128 i128; // reference arithmetic only; never overflows here

uint64_t stress_scale()
{
    const char* s = std::getenv("CHRONOS_TIMERS_STRESS_SCALE");
    const long v = (s != nullptr) ? std::strtol(s, nullptr, 10) : 1;
    return v > 0 ? static_cast<uint64_t>(v) : 1U;
}

struct handle_less
{
    bool operator()(const timer_handle& a, const timer_handle& b) const
    {
        return std::pair(a.index, a.generation) < std::pair(b.index, b.generation);
    }
};

class reference_model
{
public:
    struct timer
    {
        bool armed{false};
        int64_t expires{0};
        uint64_t seq{0};
        int64_t period{0};
        bool realtime{false};
        int64_t rt{0};
        periodic_policy policy{periodic_policy::skip};
        uint32_t max_catch_up{0};
        uint32_t epoch{0};
    };

    std::map<timer_handle, timer, handle_less> timers;
    std::map<std::pair<int64_t, uint64_t>, timer_handle> order;
    uint64_t seq{0};
    int64_t offs{0};
    uint32_t gen{0};

    void dequeue(timer& t)
    {
        order.erase({t.expires, t.seq});
    }
    void enqueue(const timer_handle& h, timer& t, bool new_seq = true)
    {
        if (new_seq)
        {
            t.seq = seq++;
        }
        order.emplace(std::pair(t.expires, t.seq), h);
    }
    void arm(const timer_handle& h, int64_t expires, int64_t period, bool realtime, int64_t rtv)
    {
        timer& t = timers.at(h);
        if (t.armed)
        {
            dequeue(t);
        }
        t.armed = true;
        t.expires = expires;
        t.period = period;
        t.realtime = realtime;
        t.rt = rtv;
        ++t.epoch;
        enqueue(h, t);
    }
    bool cancel(const timer_handle& h)
    {
        timer& t = timers.at(h);
        ++t.epoch;
        if (!t.armed)
        {
            return false;
        }
        dequeue(t);
        t.armed = false;
        t.realtime = false;
        return true;
    }
    uint32_t set_offset(int64_t o, uint32_t g)
    {
        if (o == offs && g == gen)
        {
            return 0;
        }
        offs = o;
        gen = g;
        uint32_t moved = 0;
        for (auto& [h, t] : timers)
        {
            if (t.armed && t.realtime)
            {
                dequeue(t);
                const i128 e = static_cast<i128>(t.rt) - o;
                t.expires = e > INT64_MAX   ? INT64_MAX
                            : e < INT64_MIN ? INT64_MIN
                                            : static_cast<int64_t>(e);
                enqueue(h, t, false);
                ++moved;
            }
        }
        return moved;
    }
    bool pop(int64_t now, expiry_event& out)
    {
        if (order.empty() || order.begin()->first.first > now)
        {
            return false;
        }
        const timer_handle h = order.begin()->second;
        order.erase(order.begin());
        timer& t = timers.at(h);
        i128 deadline = t.expires;
        uint64_t exps = 1;
        uint64_t missed = 0;
        bool last = true;
        if (t.period > 0)
        {
            const i128 k = (static_cast<i128>(now) - deadline) / t.period;
            i128 next = 0;
            if (t.policy == periodic_policy::catch_up)
            {
                const i128 drop = k > t.max_catch_up ? k - t.max_catch_up : 0;
                missed = static_cast<uint64_t>(drop);
                deadline += drop * t.period;
                next = deadline + t.period;
            }
            else
            {
                if (t.policy == periodic_policy::skip)
                {
                    missed = static_cast<uint64_t>(k);
                }
                else
                {
                    exps = static_cast<uint64_t>(k + 1);
                }
                next = deadline + (k + 1) * t.period;
            }
            const i128 next_rt = static_cast<i128>(t.rt) + (next - t.expires);
            if (next <= INT64_MAX && (!t.realtime || next_rt <= INT64_MAX))
            {
                t.expires = static_cast<int64_t>(next);
                t.rt = t.realtime ? static_cast<int64_t>(next_rt) : t.rt;
                enqueue(h, t);
                last = false;
            }
        }
        if (last)
        {
            t.armed = false;
            t.realtime = false;
        }
        out = {};
        out.handle = h;
        out.deadline = monotonic_time{nanoseconds{static_cast<int64_t>(deadline)}};
        out.lateness = nanoseconds{static_cast<int64_t>(now - deadline)};
        out.expirations = static_cast<uint32_t>(exps > UINT32_MAX ? UINT32_MAX : exps);
        out.missed = static_cast<uint32_t>(missed > UINT32_MAX ? UINT32_MAX : missed);
        out.arm_epoch = t.epoch;
        out.last = last;
        return true;
    }
};

template <typename Index>
class timer_model : public ::testing::Test
{
protected:
    void run(std::size_t capacity, uint64_t ops, uint64_t seed)
    {
        core::null_lock lock;
        std::vector<timer_slot<Index>> storage(capacity);
        basic_timer_queue<Index> q(std::span<timer_slot<Index>>(storage), lock);
        reference_model m;
        std::mt19937_64 rng(seed);
        std::vector<timer_handle> live;
        std::vector<timer_handle> dead;
        int64_t now = 1'000'000;
        uint64_t events = 0;
        uint64_t with_missed = 0;
        uint64_t coalesced = 0;
        uint64_t late = 0;

        auto rnd = [&](uint64_t n) { return rng() % n; };
        auto pick_live = [&]() { return live[rnd(live.size())]; };
        auto random_delay = [&]() -> int64_t
        {
            switch (rnd(4))
            {
                case 0: return static_cast<int64_t>(rnd(2000));
                case 1: return static_cast<int64_t>(rnd(2'000'000));
                case 2: return static_cast<int64_t>(rnd(5'000'000'000ULL));
                default: return static_cast<int64_t>(rnd(4)) * 1024; // granule boundaries / ties
            }
        };
        auto random_period = [&]() -> int64_t
        { return rnd(2) == 0 ? 0 : 1 + static_cast<int64_t>(rnd(rnd(2) == 0 ? 1000 : 3'000'000)); };

        for (uint64_t op = 0; op < ops; ++op)
        {
            const uint64_t kind = rnd(100);
            if (kind < 8 || live.empty())
            {
                timer_config cfg{};
                cfg.policy = static_cast<periodic_policy>(rnd(3));
                cfg.max_catch_up = static_cast<uint32_t>(rnd(6));
                const auto h = q.create(cfg);
                if (live.size() == capacity)
                {
                    ASSERT_EQ(h.error(), errc::no_resources);
                    continue;
                }
                ASSERT_TRUE(h.has_value());
                ASSERT_EQ(m.timers.count(h.value()), 0U);
                reference_model::timer t{};
                t.policy = cfg.policy;
                t.max_catch_up = cfg.max_catch_up;
                m.timers.emplace(h.value(), t);
                live.push_back(h.value());
            }
            else if (kind < 13)
            {
                const std::size_t i = rnd(live.size());
                const timer_handle h = live[i];
                const auto r = q.destroy(h);
                ASSERT_TRUE(r.has_value());
                ASSERT_EQ(r.value().was_pending, m.cancel(h));
                m.timers.erase(h);
                live[i] = live.back();
                live.pop_back();
                dead.push_back(h);
            }
            else if (kind < 15 && !dead.empty())
            {
                const timer_handle h = dead[rnd(dead.size())];
                if (m.timers.count(h) == 0U)
                {
                    ASSERT_EQ(q.arm_at(h, monotonic_time{nanoseconds{now}}), errc::stale);
                    ASSERT_EQ(q.cancel(h).error(), errc::stale);
                }
            }
            else if (kind < 40)
            {
                const timer_handle h = pick_live();
                const int64_t d = now - 500 + random_delay();
                const int64_t p = random_period();
                ASSERT_EQ(q.arm_at(h, monotonic_time{nanoseconds{d}}, nanoseconds{p}), errc::ok);
                m.arm(h, d, p, false, 0);
            }
            else if (kind < 50)
            {
                const timer_handle h = pick_live();
                const int64_t d = random_delay();
                const int64_t p = random_period();
                ASSERT_EQ(q.arm_after(h, monotonic_time{nanoseconds{now}}, nanoseconds{d},
                                      nanoseconds{p}),
                          errc::ok);
                m.arm(h, now + d, p, false, 0);
            }
            else if (kind < 58)
            {
                const timer_handle h = pick_live();
                const int64_t r = now + m.offs - 500 + random_delay();
                const int64_t p = random_period();
                ASSERT_EQ(q.arm_at_realtime(h, realtime_time{nanoseconds{r}}, nanoseconds{p}),
                          errc::ok);
                m.arm(h, r - m.offs, p, true, r);
            }
            else if (kind < 66)
            {
                const timer_handle h = pick_live();
                const auto r = q.cancel(h);
                ASSERT_TRUE(r.has_value());
                ASSERT_EQ(r.value().was_pending, m.cancel(h));
            }
            else if (kind < 68)
            {
                const int64_t step = static_cast<int64_t>(rnd(4'000'000)) - 2'000'000;
                const uint32_t g = m.gen + 1U;
                const int64_t offs = m.offs + step;
                const uint32_t moved = q.set_realtime_offset(nanoseconds{offs}, g);
                ASSERT_EQ(moved, m.set_offset(offs, g));
            }
            else
            {
                now += (rnd(10) == 0) ? static_cast<int64_t>(rnd(50'000'000))
                                      : static_cast<int64_t>(rnd(3000));
                expiry_event got{};
                expiry_event want{};
                const uint64_t budget = 1 + rnd(8);
                for (uint64_t b = 0; b < budget; ++b)
                {
                    const bool g = q.pop_expired(monotonic_time{nanoseconds{now}}, got);
                    const bool w = m.pop(now, want);
                    ASSERT_EQ(g, w) << "op " << op;
                    if (!g)
                    {
                        break;
                    }
                    ++events;
                    with_missed += got.missed > 0U ? 1U : 0U;
                    coalesced += got.expirations > 1U ? 1U : 0U;
                    late += got.lateness > nanoseconds{1'000'000} ? 1U : 0U;
                    ASSERT_EQ(got.handle, want.handle) << "op " << op;
                    ASSERT_EQ(got.deadline, want.deadline) << "op " << op;
                    ASSERT_EQ(got.lateness, want.lateness);
                    ASSERT_EQ(got.expirations, want.expirations);
                    ASSERT_EQ(got.missed, want.missed);
                    ASSERT_EQ(got.last, want.last);
                    ASSERT_EQ(got.arm_epoch, want.arm_epoch);
                    ASSERT_TRUE(q.is_current(got));
                }
            }

            // Next-deadline query and its lock-free mirror agree with the model.
            const auto nd = q.next_deadline();
            if (m.order.empty())
            {
                ASSERT_EQ(nd.error(), errc::not_found);
                ASSERT_EQ(q.peek_next_deadline().time_since_epoch().count(),
                          basic_timer_queue<Index>::k_no_deadline);
            }
            else
            {
                ASSERT_TRUE(nd.has_value());
                ASSERT_EQ(nd.value().time_since_epoch().count(), m.order.begin()->first.first)
                    << "op " << op;
                ASSERT_EQ(q.peek_next_deadline(), nd.value());
            }
        }
        const auto s = q.stats();
        EXPECT_EQ(s.allocated, live.size());
        EXPECT_EQ(s.armed, m.order.size());
        EXPECT_EQ(s.events, events);
        EXPECT_GT(events, ops / 20U);
        // The workload reaches the interesting paths, not just on-time one-shots.
        EXPECT_GT(with_missed, 0U);
        EXPECT_GT(coalesced, 0U);
        EXPECT_GT(late, 0U);
        EXPECT_GT(s.realtime_reprojections, 0U);
        EXPECT_GT(s.exhausted + (capacity > 100 ? 1U : 0U), 0U);
        std::printf(
            "events %llu missed %llu coalesced %llu late %llu reproj %llu exhausted %llu\n",
            static_cast<unsigned long long>(events), static_cast<unsigned long long>(with_missed),
            static_cast<unsigned long long>(coalesced), static_cast<unsigned long long>(late),
            static_cast<unsigned long long>(s.realtime_reprojections),
            static_cast<unsigned long long>(s.exhausted));
    }
};

using index_types = ::testing::Types<heap_index, wheel_index, list_index>;
TYPED_TEST_SUITE(timer_model, index_types);

TYPED_TEST(timer_model, matches_reference_small_capacity_with_exhaustion)
{
    this->run(24, 60'000 * stress_scale(), 1);
}

TYPED_TEST(timer_model, matches_reference_large_capacity)
{
    // The sorted list is O(n) per insert; keep its share of the run small.
    const bool list = std::is_same_v<TypeParam, list_index>;
    this->run(list ? 256 : 1024, (list ? 30'000 : 120'000) * stress_scale(), 2);
}

} // namespace
} // namespace chronos::timers
