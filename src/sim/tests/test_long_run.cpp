// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Accelerated numerical simulation of long durations (ctest label "stress"). Thirty simulated
// days run in seconds of host time; this exercises counter rollover, accumulation and drift
// arithmetic over long spans, not wall-clock endurance of a running process.

#include "chronos/sim/oscillator.hpp"
#include "chronos/sim/sim_clocksource.hpp"
#include "chronos/sim/timekeeper_driver.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

constexpr double k_offset_ppm = 35.0;
constexpr double k_aging_ppm_per_day = 0.2;
constexpr int64_t k_days = 30;

/// Closed-form phase error (s) of a clock with y(t) = a + b t, corrected by rate factor
/// (1 + f): integral of ((1 + a + b t)(1 + f) - 1) dt from 0 to t.
double expected_error_s(double t_s, double f)
{
    const double a = k_offset_ppm * 1e-6;
    const double b = k_aging_ppm_per_day * 1e-6 / 86'400.0;
    return (a + f + a * f) * t_s + b * (1.0 + f) * t_s * t_s / 2.0;
}

TEST(long_run, thirty_days_of_32_bit_counter_with_drift_into_timekeeper)
{
    engine eng;
    oscillator_config oc;
    oc.nominal_hz = 24'000'000;
    oc.offset_ppm = k_offset_ppm;
    oc.aging_ppm_per_day = k_aging_ppm_per_day;
    oc.segment = 10s;
    oscillator osc{oc};
    sim_clocksource_config cc;
    cc.width_bits = 32; // wraps every ~179 s: ~14 500 wraps in 30 days
    sim_clocksource counter{eng, osc, cc};

    timekeeper_driver drv{eng, counter};
    // The timekeeper counts an update as late when more than max_update_interval worth of
    // nominal ticks elapsed; with a +35 ppm counter a 1 s true-time period always exceeds that,
    // so the integrator-side period is 999 ms.
    ASSERT_EQ(drv.start(999ms), errc::ok);
    timekeeping::timekeeper& tk = drv.tk();
    // Discipline-style correction of the known initial offset; aging is left uncorrected.
    const double f = -k_offset_ppm * 1e-6;
    ASSERT_EQ(tk.set_frequency(frequency_offset::from_ppb(-35'000)), errc::ok);

    int64_t last_raw = 0;
    int64_t last_mono = 0;
    uint64_t checks = 0;
    bool monotonic = true;
    double worst_raw_vs_counter_ns = 0.0;
    eng.schedule_periodic(
        true_time{0s}, 1s,
        [&]
        {
            const int64_t raw = tk.raw_monotonic_now().time_since_epoch().count();
            const int64_t mono = tk.monotonic_now().time_since_epoch().count();
            monotonic = monotonic && raw >= last_raw && mono >= last_mono;
            last_raw = raw;
            last_mono = mono;
            ++checks;
            if (checks % 3600U == 0U)
            {
                // raw_monotonic is the counter at nominal rate: compare with the exact conversion.
                const double diff = static_cast<double>(raw - osc.nominal_ns_at(eng.now()));
                worst_raw_vs_counter_ns = std::max(worst_raw_vs_counter_ns, std::fabs(diff));
            }
        },
        100);

    eng.run_until(true_time{std::chrono::hours{24 * k_days}});

    EXPECT_TRUE(monotonic);
    EXPECT_EQ(checks, static_cast<uint64_t>(k_days * 86'400 + 1));
    const timekeeping::timekeeper_stats st = tk.stats();
    EXPECT_EQ(st.late_updates, 0U);
    EXPECT_EQ(st.updates, static_cast<uint64_t>(k_days * 86'400'000 / 999));

    const double t_s = static_cast<double>(k_days * 86'400);
    const double true_ns = t_s * 1e9;
    // Oscillator alone against the closed form: within a microsecond after 30 days.
    const double osc_error_s = (static_cast<double>(osc.nominal_ns_at(eng.now())) - true_ns) / 1e9;
    EXPECT_NEAR(osc_error_s, expected_error_s(t_s, 0.0), 1e-6);
    // Timekeeper raw clock tracks its counter; the residual is mult/shift scaling precision.
    EXPECT_LT(worst_raw_vs_counter_ns, 1e-9 * true_ns);
    // Corrected monotonic: only aging (and the second-order a*f term) remains, ~7.8 s.
    const double mono_error_s =
        (static_cast<double>(tk.monotonic_now().time_since_epoch().count()) - true_ns) / 1e9;
    EXPECT_NEAR(mono_error_s, expected_error_s(t_s, f), 1e-9 * t_s + 1e-6);
    EXPECT_GT(mono_error_s, 7.7);
    RecordProperty("osc_error_s", std::to_string(osc_error_s));
    RecordProperty("mono_error_s", std::to_string(mono_error_s));
    RecordProperty("worst_raw_vs_counter_ns", std::to_string(worst_raw_vs_counter_ns));
}

TEST(long_run, repeated_rollover_of_narrow_counter_with_overflow_interrupts)
{
    // 16-bit counter at 32.768 kHz wraps every 2 s: 1.3 million wraps in 30 days.
    engine eng;
    oscillator_config oc;
    oc.nominal_hz = 32'768;
    oc.offset_ppm = -20.0;
    oc.temp_quadratic_ppm_per_c2 = -0.034;
    oc.temperature = {{true_time{0s}, 25.0},
                      {true_time{std::chrono::hours{24 * 15}}, -5.0},
                      {true_time{std::chrono::hours{24 * 30}}, 25.0}};
    oc.segment = 60s;
    oscillator osc{oc};
    sim_clocksource_config cc;
    cc.width_bits = 16;
    sim_clocksource counter{eng, osc, cc};
    sim_overflow_counter hw{eng, counter, 30us};
    clocksource::overflow_extender ext{hw, 16};
    hw.start([&] { ext.on_overflow(); });
    uint64_t mismatches = 0;
    uint64_t last = 0;
    bool increasing = true;
    eng.schedule_periodic(true_time{0s}, 977ms,
                          [&]
                          {
                              const uint64_t v = ext.read();
                              mismatches += (v != counter.extended_at(eng.now())) ? 1U : 0U;
                              increasing = increasing && v >= last;
                              last = v;
                          });
    eng.run_until(true_time{std::chrono::hours{24 * k_days}});
    EXPECT_EQ(mismatches, 0U);
    EXPECT_TRUE(increasing);
    EXPECT_GT(hw.wraps(), 1'290'000U);
    EXPECT_EQ(hw.serviced(), hw.wraps());
}

} // namespace
} // namespace chronos::sim
