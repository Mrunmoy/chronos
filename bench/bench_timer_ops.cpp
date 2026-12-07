// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Timer queue operations for each index with 1 024 other timers armed at random deadlines in
// [1 s, 2 s): arm + cancel of one timer, re-arm (reschedule) of an armed timer, and arm + expire
// (arm at now, pop it). Null lock, single thread, injected time. src/timers/bench has the wider
// workload comparison (drain, churn, ties) used to pick the default index.

#include "bench_harness.hpp"

#include "chronos/core/lock.hpp"
#include "chronos/timers/timer_queue.hpp"

#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace
{

using namespace chronos;
using namespace chronos::timers;

constexpr std::size_t k_background = 1024;

monotonic_time at(int64_t ns)
{
    return monotonic_time{nanoseconds{ns}};
}

template <typename Index>
void run_index(bench::runner& r, const char* name)
{
    core::null_lock lock;
    std::vector<timer_slot<Index>> storage(k_background + 1U);
    basic_timer_queue<Index> q{std::span<timer_slot<Index>>(storage), lock};
    std::mt19937_64 rng{42};
    std::vector<int64_t> deadlines(4096);
    for (auto& d : deadlines)
    {
        d = 1'000'000'000 + static_cast<int64_t>(rng() % 1'000'000'000ULL);
    }
    std::vector<timer_handle> bg;
    for (std::size_t i = 0; i < k_background; ++i)
    {
        bg.push_back(q.create({}).value());
        if (q.arm_at(bg.back(), at(deadlines[i])) != errc::ok)
        {
            std::abort();
        }
    }
    const timer_handle t = q.create({}).value();
    const std::string prefix = name;

    r.run((prefix + ": arm_at + cancel").c_str(), [&](unsigned long long i) {
        (void)q.arm_at(t, at(deadlines[i & 4095U]));
        bench::do_not_optimize(q.cancel(t).has_value());
    });
    r.run((prefix + ": re-arm armed timer").c_str(), [&](unsigned long long i) {
        bench::do_not_optimize(q.arm_at(bg[i & (k_background - 1U)], at(deadlines[i & 4095U])));
    });
    // Background deadlines are >= 1 s and now is 0: only the timer armed at 0 is due.
    r.run((prefix + ": arm + pop_expired").c_str(), [&](unsigned long long) {
        (void)q.arm_at(t, at(0));
        expiry_event e{};
        bench::do_not_optimize(q.pop_expired(at(0), e));
    });
    r.run((prefix + ": next_deadline").c_str(), [&](unsigned long long) {
        bench::do_not_optimize(q.next_deadline().has_value());
    });
}

} // namespace

int main(int argc, char** argv)
{
    bench::runner r{argc, argv, "Timer queue (1 024 armed background timers)"};
    run_index<heap_index>(r, "heap");
    run_index<wheel_index>(r, "wheel");
    run_index<list_index>(r, "list");
    return 0;
}
