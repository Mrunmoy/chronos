// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Host micro-benchmark of the timer queue indices (heap, hierarchical wheel, sorted list).
// Single thread, null lock, virtual time; each figure is the median of k_repeats runs of
// nanoseconds per operation. Host numbers compare the algorithms; they are not real-time
// guarantees for any target.
//
// Workloads (n = timers armed):
//   arm      arm n idle timers at uniform random deadlines in [0, 1 s)
//   cancel   cancel the n armed timers in random order
//   rearm    reschedule a random armed timer to a new random deadline (n stay armed)
//   next     next_deadline() on a queue of n, interleaved with one rearm per query so cached
//            minima are invalidated as in real use
//   drain    pop all n one-shots in deadline order
//   churn    steady state: time advances 1 us per step, expired timers are re-armed 0-1 ms
//            ahead (periodic-like), and 1 in 4 steps cancels and re-arms a random timer;
//            ns per queue operation
//   ties     pop n one-shots that all share one deadline (bucket-scan worst case)

#include "chronos/timers/timer_queue.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <type_traits>
#include <vector>

namespace
{

using namespace chronos;
using namespace chronos::timers;

constexpr int k_repeats = 7;

monotonic_time at(int64_t ns)
{
    return monotonic_time{nanoseconds{ns}};
}

double elapsed_ns(std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b)
{
    return static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
}

volatile int64_t g_sink = 0;

struct figures
{
    double arm, cancel, rearm, next, drain, churn, ties;
};

template <typename Index>
figures run_once(std::size_t n, uint64_t seed)
{
    core::null_lock lock;
    std::vector<timer_slot<Index>> storage(n);
    basic_timer_queue<Index> q(std::span<timer_slot<Index>>(storage), lock);
    std::mt19937_64 rng(seed);
    std::vector<timer_handle> hs(n);
    for (auto& h : hs)
    {
        h = q.create({}).value();
    }
    std::vector<int64_t> deadlines(n);
    for (auto& d : deadlines)
    {
        d = static_cast<int64_t>(rng() % 1'000'000'000ULL);
    }
    figures f{};
    const auto count = static_cast<double>(n);

    auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < n; ++i)
    {
        if (q.arm_at(hs[i], at(deadlines[i])) != errc::ok)
        {
            std::abort();
        }
    }
    auto t1 = std::chrono::steady_clock::now();
    f.arm = elapsed_ns(t0, t1) / count;

    const std::size_t ops = std::max<std::size_t>(n, 20'000);
    std::vector<std::size_t> pick(ops);
    std::vector<int64_t> fresh(ops);
    for (std::size_t i = 0; i < ops; ++i)
    {
        pick[i] = static_cast<std::size_t>(rng() % n);
        fresh[i] = static_cast<int64_t>(rng() % 1'000'000'000ULL);
    }
    t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < ops; ++i)
    {
        if (q.arm_at(hs[pick[i]], at(fresh[i])) != errc::ok)
        {
            std::abort();
        }
    }
    t1 = std::chrono::steady_clock::now();
    f.rearm = elapsed_ns(t0, t1) / static_cast<double>(ops);

    t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < ops; ++i)
    {
        g_sink = g_sink + q.next_deadline().value().time_since_epoch().count();
        if (q.arm_at(hs[pick[i]], at(fresh[ops - 1U - i])) != errc::ok)
        {
            std::abort();
        }
    }
    t1 = std::chrono::steady_clock::now();
    f.next = elapsed_ns(t0, t1) / static_cast<double>(ops) - f.rearm;

    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        order[i] = i;
    }
    std::shuffle(order.begin(), order.end(), rng);
    t0 = std::chrono::steady_clock::now();
    for (const std::size_t i : order)
    {
        if (!q.cancel(hs[i]).has_value())
        {
            std::abort();
        }
    }
    t1 = std::chrono::steady_clock::now();
    f.cancel = elapsed_ns(t0, t1) / count;

    for (std::size_t i = 0; i < n; ++i)
    {
        if (q.arm_at(hs[i], at(deadlines[i])) != errc::ok)
        {
            std::abort();
        }
    }
    expiry_event e{};
    t0 = std::chrono::steady_clock::now();
    std::size_t popped = 0;
    while (q.pop_expired(at(INT64_MAX), e))
    {
        ++popped;
    }
    t1 = std::chrono::steady_clock::now();
    if (popped != n)
    {
        std::abort();
    }
    f.drain = elapsed_ns(t0, t1) / count;

    // Steady-state churn.
    int64_t now = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        if (q.arm_at(hs[i], at(now + static_cast<int64_t>(rng() % 1'000'000))) != errc::ok)
        {
            std::abort();
        }
    }
    uint64_t queue_ops = 0;
    constexpr std::size_t steps = 20'000;
    std::vector<int64_t> jitter(4096);
    for (auto& j : jitter)
    {
        j = static_cast<int64_t>(rng() % 1'000'000);
    }
    std::size_t jx = 0;
    t0 = std::chrono::steady_clock::now();
    for (std::size_t s = 0; s < steps; ++s)
    {
        now += 1000;
        while (q.pop_expired(at(now), e))
        {
            const int64_t next = now + jitter[jx++ & 4095U];
            if (q.arm_at(e.handle, at(next)) != errc::ok)
            {
                std::abort();
            }
            queue_ops += 2;
        }
        ++queue_ops; // the final, empty pop
        if ((s & 3U) == 0U)
        {
            const timer_handle h = hs[pick[s % ops]];
            if (!q.cancel(h).has_value() || q.arm_at(h, at(now + jitter[jx++ & 4095U])) != errc::ok)
            {
                std::abort();
            }
            queue_ops += 2;
        }
    }
    t1 = std::chrono::steady_clock::now();
    f.churn = elapsed_ns(t0, t1) / static_cast<double>(queue_ops);

    // Worst case for bucketed structures: every timer on the same deadline. Quadratic for the
    // wheel, so it is skipped there above 4096 timers.
    if (std::is_same_v<Index, wheel_index> && n > 4096U)
    {
        f.ties = -1.0;
        return f;
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        if (!q.cancel(hs[i]).has_value() || q.arm_at(hs[i], at(now + 5000)) != errc::ok)
        {
            std::abort();
        }
    }
    t0 = std::chrono::steady_clock::now();
    popped = 0;
    while (q.pop_expired(at(now + 5000), e))
    {
        ++popped;
    }
    t1 = std::chrono::steady_clock::now();
    if (popped != n)
    {
        std::abort();
    }
    f.ties = elapsed_ns(t0, t1) / count;
    return f;
}

double median(std::vector<double> v)
{
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

template <typename Index>
void run(const char* name, std::size_t n)
{
    std::vector<double> arm, cancel, rearm, next, drain, churn, ties;
    for (int r = 0; r < k_repeats; ++r)
    {
        const figures f = run_once<Index>(n, 1000U + static_cast<uint64_t>(r));
        arm.push_back(f.arm);
        cancel.push_back(f.cancel);
        rearm.push_back(f.rearm);
        next.push_back(f.next);
        drain.push_back(f.drain);
        churn.push_back(f.churn);
        ties.push_back(f.ties);
    }
    std::printf("%-6s %7zu %8.1f %8.1f %8.1f %8.1f %8.1f %8.1f %8.1f\n", name, n, median(arm),
                median(cancel), median(rearm), median(next), median(drain), median(churn),
                median(ties));
    std::fflush(stdout);
}

} // namespace

int main()
{
    std::printf("timer queue benchmark: ns/op, median of %d runs\n", k_repeats);
    std::printf("%-6s %7s %8s %8s %8s %8s %8s %8s %8s\n", "index", "n", "arm", "cancel", "rearm",
                "next", "drain", "churn", "ties");
    for (const std::size_t n : {16U, 256U, 4096U, 65536U})
    {
        run<heap_index>("heap", n);
        run<wheel_index>("wheel", n);
        if (n <= 4096U)
        {
            run<list_index>("list", n);
        }
    }
    return 0;
}
