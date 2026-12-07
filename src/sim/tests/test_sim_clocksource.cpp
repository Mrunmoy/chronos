// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/clocksource/counter_extender.hpp"
#include "chronos/sim/sim_clocksource.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

oscillator_config osc_at(uint64_t hz, double ppm = 0.0)
{
    oscillator_config c;
    c.nominal_hz = hz;
    c.offset_ppm = ppm;
    return c;
}

TEST(sim_clocksource, reports_configuration_in_info)
{
    engine eng;
    oscillator osc{osc_at(32'768)};
    sim_clocksource_config cfg;
    cfg.width_bits = 24;
    cfg.read_latency = 300ns;
    cfg.frequency_tolerance_ppm = 50;
    sim_clocksource cs{eng, osc, cfg};
    EXPECT_EQ(cs.info().frequency_hz, 32'768U);
    EXPECT_EQ(cs.info().width_bits, 24U);
    EXPECT_EQ(cs.info().mask(), 0xFFFFFFU);
    EXPECT_EQ(cs.info().read_latency, 300ns);
    EXPECT_EQ(cs.info().frequency_tolerance_ppm, 50U);
}

TEST(sim_clocksource, follows_oscillator_and_masks_to_width)
{
    engine eng;
    oscillator osc{osc_at(1'000'000)};
    sim_clocksource_config cfg;
    cfg.width_bits = 16;
    sim_clocksource cs{eng, osc, cfg};
    eng.run_for(100ms);
    EXPECT_EQ(cs.extended_at(eng.now()), 100'000U);
    EXPECT_EQ(cs.read(), 100'000U & 0xFFFFU);
    EXPECT_EQ(cs.reads(), 1U);
}

TEST(sim_clocksource, down_counter_is_normalised_by_read)
{
    engine eng;
    oscillator osc{osc_at(1'000'000)};
    sim_clocksource_config cfg;
    cfg.width_bits = 16;
    cfg.direction = clocksource::count_direction::down;
    sim_clocksource cs{eng, osc, cfg};
    eng.run_for(1ms);
    EXPECT_EQ(cs.raw_register(), 0xFFFFU - 1000U);
    EXPECT_EQ(cs.read(), 1000U);
    EXPECT_EQ(cs.info().direction, clocksource::count_direction::down);
}

TEST(sim_clocksource, quantisation_and_read_latency)
{
    engine eng;
    oscillator osc{osc_at(1'000'000'000)};
    sim_clocksource_config cfg;
    cfg.width_bits = 64;
    cfg.quantum_ticks = 16;
    cfg.read_latency = 40ns;
    sim_clocksource cs{eng, osc, cfg};
    eng.run_for(1000ns);
    EXPECT_EQ(cs.read(), 1040U);
    eng.run_for(7ns);
    EXPECT_EQ(cs.read(), 1040U); // 1047 quantised down to a multiple of 16
    eng.run_for(9ns);
    EXPECT_EQ(cs.read(), 1056U);
    EXPECT_EQ(cs.time_of_extended(1057), true_time{1072ns});
}

TEST(sim_clocksource, read_jitter_is_bounded_and_seeded)
{
    engine eng;
    oscillator osc{osc_at(1'000'000'000)};
    sim_clocksource_config cfg;
    cfg.width_bits = 64;
    cfg.read_latency = 100ns;
    cfg.read_jitter = 50ns;
    cfg.seed = 5;
    sim_clocksource a{eng, osc, cfg};
    sim_clocksource b{eng, osc, cfg};
    eng.run_for(1ms);
    uint64_t lo = UINT64_MAX;
    uint64_t hi = 0;
    for (int i = 0; i < 1000; ++i)
    {
        const uint64_t v = a.read();
        ASSERT_EQ(v, b.read());
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    EXPECT_GE(lo, 1'000'100U);
    EXPECT_EQ(hi, 1'000'150U);
}

// Jitter delays a sample but never reorders samples: reads at one instant are non-decreasing,
// so a consumer never sees a backwards step that it would read as a near-full counter wrap.
TEST(sim_clocksource, jittered_reads_never_go_backwards)
{
    engine eng;
    oscillator osc{osc_at(1'000'000'000)};
    sim_clocksource_config cfg;
    cfg.width_bits = 32;
    cfg.read_latency = 10ns;
    cfg.read_jitter = 500ns;
    cfg.seed = 11;
    sim_clocksource cs{eng, osc, cfg};
    uint64_t prev = cs.read();
    for (int step = 0; step < 2000; ++step)
    {
        for (int i = 0; i < 4; ++i)
        {
            const uint64_t v = cs.read();
            ASSERT_GE(v, prev) << "step " << step;
            ASSERT_LE(v - prev, 1000U);
            prev = v;
        }
        eng.run_for(100ns);
    }
}

TEST(sim_clocksource, software_extender_tracks_many_wraps)
{
    engine eng;
    oscillator osc{osc_at(24'000'000, 47.0)};
    sim_clocksource_config cfg;
    cfg.width_bits = 16; // wraps every ~2.7 ms
    sim_clocksource cs{eng, osc, cfg};
    clocksource::software_extender ext{cfg.width_bits};
    const nanoseconds interval = cs.info().max_observation_interval() / 2;
    ASSERT_GT(interval, 0ns);
    uint64_t wraps = 0;
    uint64_t prev = 0;
    for (int i = 0; i < 200'000; ++i)
    {
        eng.run_for(interval);
        const uint64_t raw = cs.read();
        if (raw < (prev & 0xFFFFU))
        {
            ++wraps;
        }
        const uint64_t extended = ext.extend(raw);
        ASSERT_EQ(extended, cs.extended_at(eng.now())) << i;
        prev = extended;
    }
    EXPECT_GT(wraps, 50'000U);
}

TEST(sim_clocksource, software_extender_loses_periods_when_observed_too_rarely)
{
    engine eng;
    oscillator osc{osc_at(1'000'000)};
    sim_clocksource_config cfg;
    cfg.width_bits = 12; // 4.096 ms period
    sim_clocksource cs{eng, osc, cfg};
    clocksource::software_extender ext{cfg.width_bits};
    eng.run_for(1ms);
    (void)ext.extend(cs.read());
    eng.run_for(9ms); // more than two periods unobserved
    EXPECT_EQ(ext.extend(cs.read()), cs.extended_at(eng.now()) - 2U * 4096U);
}

TEST(sim_overflow_counter, interrupt_assisted_extension_over_many_wraps)
{
    engine eng;
    oscillator osc{osc_at(48'000'000, -12.5)};
    sim_clocksource_config cfg;
    cfg.width_bits = 16; // ~1.37 ms period
    sim_clocksource cs{eng, osc, cfg};
    sim_overflow_counter hw{eng, cs, 20us};
    clocksource::overflow_extender ext{hw, cfg.width_bits};
    hw.start([&] { ext.on_overflow(); });
    // Sample at awkward offsets, including inside the wrap-to-ISR window.
    for (int i = 0; i < 100'000; ++i)
    {
        eng.run_for(nanoseconds{137'013 + (i % 7) * 1'001});
        ASSERT_EQ(ext.read(), cs.extended_at(eng.now())) << i;
    }
    EXPECT_GT(hw.wraps(), 10'000U);
    EXPECT_EQ(hw.serviced(), hw.wraps());
}

TEST(sim_overflow_counter, dropped_interrupt_loses_exactly_one_period)
{
    engine eng;
    oscillator osc{osc_at(1'000'000)};
    sim_clocksource_config cfg;
    cfg.width_bits = 10;
    sim_clocksource cs{eng, osc, cfg};
    sim_overflow_counter hw{eng, cs, 1us};
    clocksource::overflow_extender ext{hw, cfg.width_bits};
    hw.start([&] { ext.on_overflow(); });
    eng.run_for(5ms);
    ASSERT_EQ(ext.read(), cs.extended_at(eng.now()));
    hw.drop_interrupts(1);
    eng.run_for(5ms);
    EXPECT_EQ(ext.read(), cs.extended_at(eng.now()) - 1024U);
}

} // namespace
} // namespace chronos::sim
