// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/oscillator.hpp"
#include "sim_vectors.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;
using namespace refvec;

oscillator_config config_from(const oscillator_case& c)
{
    oscillator_config cfg;
    cfg.nominal_hz = c.hz;
    cfg.offset_ppm = c.offset_ppm;
    cfg.aging_ppm_per_day = c.aging_ppm_per_day;
    cfg.turnover_c = c.turnover_c;
    cfg.temp_linear_ppm_per_c = c.c1;
    cfg.temp_quadratic_ppm_per_c2 = c.c2;
    cfg.random_walk_ppm_per_sqrt_s = c.random_walk;
    cfg.seed = c.seed;
    cfg.segment = nanoseconds{c.segment_ns};
    cfg.initial_ticks = c.initial_ticks;
    for (int i = 0; i < c.temperature_count; ++i)
    {
        cfg.temperature.push_back(
            {true_time{nanoseconds{c.temperature[i].t_ns}}, c.temperature[i].value});
    }
    cfg.history_segments = std::size_t{1} << 20U;
    return cfg;
}

void add_steps(oscillator& osc, const oscillator_case& c)
{
    for (int i = 0; i < c.step_count; ++i)
    {
        ASSERT_EQ(osc.add_frequency_step(true_time{nanoseconds{c.steps[i].t_ns}}, c.steps[i].value),
                  errc::ok);
    }
}

TEST(oscillator, matches_independent_reference_model)
{
    constexpr std::size_t k_cases = sizeof(k_oscillator_cases) / sizeof(k_oscillator_cases[0]);
    for (std::size_t ci = 0; ci < k_cases; ++ci)
    {
        const oscillator_case& c = k_oscillator_cases[ci];
        oscillator osc{config_from(c)};
        add_steps(osc, c);
        int checked = 0;
        for (const auto& q : k_oscillator_queries)
        {
            if (q.case_index != static_cast<int>(ci))
            {
                continue;
            }
            const uint64_t got = osc.ticks_at(true_time{nanoseconds{q.t_ns}});
            const auto diff = static_cast<int64_t>(got - q.exact_ticks);
            if (c.random_walk == 0.0)
            {
                // Same documented algorithm, implemented independently: bit-exact.
                ASSERT_EQ(got, q.exact_ticks) << "case " << ci << " t=" << q.t_ns;
                // Continuous-model integral: the segmentation error stays below a tick.
                EXPECT_NEAR(static_cast<double>(got), q.analytic_ticks,
                            static_cast<double>(c.tolerance_ticks))
                    << "case " << ci << " t=" << q.t_ns;
            }
            else
            {
                // Normal transform compared against Python's libm log: allow a few ticks.
                EXPECT_LE(std::llabs(diff), c.tolerance_ticks) << "case " << ci << " t=" << q.t_ns;
            }
            ++checked;
        }
        EXPECT_GT(checked, 40) << "case " << ci;
    }
}

TEST(oscillator, phase_is_independent_of_query_order)
{
    const oscillator_case& c = k_oscillator_cases[2];
    oscillator forward{config_from(c)};
    oscillator sparse{config_from(c)};
    add_steps(forward, c);
    add_steps(sparse, c);
    for (int64_t t = 0; t <= 20'000'000'000; t += 9'999'991)
    {
        (void)forward.ticks_at(true_time{nanoseconds{t}});
    }
    EXPECT_EQ(forward.ticks_at(true_time{nanoseconds{19'999'999'999}}),
              sparse.ticks_at(true_time{nanoseconds{19'999'999'999}}));
    EXPECT_EQ(forward.ticks_at(true_time{nanoseconds{1'234'567'891}}),
              sparse.ticks_at(true_time{nanoseconds{1'234'567'891}}));
}

TEST(oscillator, ticks_never_decrease_and_inverse_is_exact)
{
    oscillator_config cfg;
    cfg.nominal_hz = 32'768;
    cfg.offset_ppm = 20.0;
    cfg.random_walk_ppm_per_sqrt_s = 0.01;
    cfg.seed = 3;
    cfg.segment = 250ms;
    oscillator osc{cfg};
    uint64_t prev = 0;
    for (int64_t t = 0; t < 60'000'000'000; t += 7'654'321)
    {
        const uint64_t now = osc.ticks_at(true_time{nanoseconds{t}});
        ASSERT_GE(now, prev);
        prev = now;
    }
    for (uint64_t target = 1; target < 1'900'000; target += 12'347)
    {
        const true_time t = osc.time_at_ticks(target);
        ASSERT_GE(osc.ticks_at(t), target);
        ASSERT_LT(osc.ticks_at(t - 1ns), target);
    }
}

TEST(oscillator, frequency_error_reports_model_terms)
{
    oscillator_config cfg;
    cfg.nominal_hz = 10'000'000;
    cfg.offset_ppm = 10.0;
    oscillator osc{cfg};
    EXPECT_NEAR(osc.frequency_error_at(true_time{5s}), 10e-6, 1e-14);
    ASSERT_EQ(osc.add_frequency_step(true_time{10s}, -25.0), errc::ok);
    EXPECT_NEAR(osc.frequency_error_at(true_time{10s}), -15e-6, 1e-14);
    EXPECT_NEAR(osc.frequency_error_at(true_time{10s} - 1ns), 10e-6, 1e-14);
    // The timeline up to 10 s is generated; a step inside it is refused.
    EXPECT_EQ(osc.add_frequency_step(true_time{3s}, 1.0), errc::invalid_state);
    EXPECT_EQ(osc.add_frequency_step(true_time{-1s}, 1.0), errc::invalid_argument);
}

TEST(oscillator, nominal_rate_is_exact)
{
    oscillator_config cfg;
    cfg.nominal_hz = 1'000'000'000;
    cfg.segment = std::chrono::hours{1};
    oscillator osc{cfg};
    EXPECT_EQ(osc.nominal_ns_at(true_time{12345ns}), 12345);
    EXPECT_EQ(osc.ticks_at(true_time{std::chrono::hours{24 * 365}}), 31'536'000'000'000'000ULL);
}

TEST(oscillator, history_window_bounds_memory)
{
    oscillator_config cfg;
    cfg.nominal_hz = 1'000'000;
    cfg.segment = 1ms;
    cfg.history_segments = 100;
    oscillator osc{cfg};
    (void)osc.ticks_at(true_time{10s});
    EXPECT_EQ(osc.segments_generated(), 10'001U);
    EXPECT_EQ(osc.ticks_at(true_time{9'950ms}), 9'950'000U);
    EXPECT_DEATH((void)osc.ticks_at(true_time{1s}), "older than the retained history");
}

} // namespace
} // namespace chronos::sim
