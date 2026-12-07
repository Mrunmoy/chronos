// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file bench_harness.hpp
/// @brief Minimal host micro-benchmark harness (no external dependency).
///
/// Method: each benchmark runs k_batches batches of k_per_batch calls, timed with
/// std::chrono::steady_clock around the whole batch; the reported figures are the median and
/// 99th percentile of the per-batch mean ns/call. The loop overhead and the do_not_optimize
/// barrier are included. Host figures compare algorithms and catch regressions; they are not
/// latency guarantees for any target.
///
/// Output is a markdown table on stdout. `--quick` runs 21 batches of 2 000 calls instead of
/// 201 batches of 20 000 (smoke runs in CI).

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

namespace chronos::bench
{

/// @brief Keep @p value (and everything it depends on) alive without emitting code.
template <typename T>
inline void do_not_optimize(const T& value) noexcept
{
    asm volatile("" : : "r,m"(value) : "memory");
}

class runner
{
public:
    runner(int argc, char** argv, const char* title)
    {
        for (int i = 1; i < argc; ++i)
        {
            if (std::strcmp(argv[i], "--quick") == 0)
            {
                m_batches = 21;
                m_per_batch = 2'000;
            }
        }
        std::printf("## %s\n\n", title);
        std::printf("Compiler: %s; %d batches x %d calls; median and p99 of per-batch mean.\n\n",
                    compiler(), m_batches, m_per_batch);
        std::printf("| Benchmark | median ns/op | p99 ns/op |\n|---|---:|---:|\n");
    }

    /// @brief Time @p op (a callable taking the call index).
    template <typename F>
    void run(const char* name, F&& op)
    {
        std::vector<double> ns;
        ns.reserve(static_cast<std::size_t>(m_batches));
        unsigned long long index = 0;
        for (int b = 0; b < m_batches; ++b)
        {
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < m_per_batch; ++i)
            {
                op(index++);
            }
            const auto t1 = std::chrono::steady_clock::now();
            ns.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count() / m_per_batch);
        }
        std::sort(ns.begin(), ns.end());
        const auto n = ns.size();
        std::printf("| %s | %.2f | %.2f |\n", name, ns[n / 2], ns[(n * 99) / 100]);
        std::fflush(stdout);
    }

private:
    static const char* compiler() noexcept
    {
#if defined(__clang__)
        return "clang " __clang_version__;
#elif defined(__GNUC__)
        return "gcc " __VERSION__;
#else
        return "unknown";
#endif
    }

    int m_batches{201};
    int m_per_batch{20'000};
};

} // namespace chronos::bench
