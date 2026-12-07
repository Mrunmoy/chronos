// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Host micro-benchmark of timekeeper operations. Reports median and p99 of per-batch averages;
// host numbers characterise the algorithm, not real-time guarantees on any target.

#include "chronos/timekeeping/timekeeper.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <vector>

namespace
{

class host_counter final : public chronos::clocksource::clocksource
{
public:
    host_counter()
    {
        m_info.frequency_hz = 1'000'000'000;
        m_info.width_bits = 64;
    }
    [[nodiscard]] uint64_t read() const noexcept override
    {
        timespec ts{};
        clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
        return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000U + static_cast<uint64_t>(ts.tv_nsec);
    }
    [[nodiscard]] const chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    chronos::clocksource::clocksource_info m_info{};
};

class counting_counter final : public chronos::clocksource::clocksource
{
public:
    counting_counter()
    {
        m_info.frequency_hz = 24'000'000;
        m_info.width_bits = 32;
    }
    [[nodiscard]] uint64_t read() const noexcept override
    {
        return m_value.fetch_add(7, std::memory_order_relaxed) & 0xFFFF'FFFFU;
    }
    [[nodiscard]] const chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    mutable std::atomic<uint64_t> m_value{0};
    chronos::clocksource::clocksource_info m_info{};
};

template <typename F>
void run(const char* name, F&& op)
{
    constexpr int k_batches = 201;
    constexpr int k_per_batch = 20'000;
    std::vector<double> ns_per_op;
    ns_per_op.reserve(k_batches);
    for (int b = 0; b < k_batches; ++b)
    {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < k_per_batch; ++i)
        {
            op();
        }
        const auto t1 = std::chrono::steady_clock::now();
        ns_per_op.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count() / k_per_batch);
    }
    std::sort(ns_per_op.begin(), ns_per_op.end());
    std::printf("%-44s median %8.2f ns  p99 %8.2f ns\n", name, ns_per_op[k_batches / 2],
                ns_per_op[(k_batches * 99) / 100]);
}

volatile int64_t g_sink = 0;

} // namespace

int main()
{
    using namespace chronos;
    host_counter hc;
    counting_counter cc;
    core::null_lock lock;
    timekeeping::timekeeper tk_host(hc, lock);
    timekeeping::timekeeper tk_cnt(cc, lock);
    if (tk_host.init() != errc::ok || tk_cnt.init() != errc::ok)
    {
        return 1;
    }
    run("clock_gettime(CLOCK_MONOTONIC_RAW) baseline", [&] { g_sink = static_cast<int64_t>(hc.read()); });
    run("monotonic_now (host counter)", [&] { g_sink = tk_host.monotonic_now().time_since_epoch().count(); });
    run("monotonic_now (synthetic 32-bit counter)", [&] { g_sink = tk_cnt.monotonic_now().time_since_epoch().count(); });
    run("realtime_now (synthetic)", [&] { g_sink = tk_cnt.realtime_now().time_since_epoch().count(); });
    run("now(clock_id::boottime) (synthetic)", [&] { g_sink = tk_cnt.now(clock_id::boottime).value().count(); });
    run("try_now(monotonic, 4) (synthetic)", [&] { g_sink = tk_cnt.try_now(clock_id::monotonic, 4).value().count(); });
    run("update (synthetic)", [&] { tk_cnt.update(); });
    int64_t ppb = 0;
    run("set_frequency (synthetic)", [&] {
        ppb = (ppb + 37) % 100'000;
        g_sink = static_cast<int64_t>(tk_cnt.set_frequency(frequency_offset::from_ppb(ppb)));
    });
    run("ticks_for (synthetic)", [&] {
        g_sink = static_cast<int64_t>(tk_cnt.ticks_for(monotonic_time{std::chrono::milliseconds{5}}).value.value);
    });
    std::printf("sizeof(timekeeper) = %zu bytes\n", sizeof(timekeeping::timekeeper));
    return 0;
}
