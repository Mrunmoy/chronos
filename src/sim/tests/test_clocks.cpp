// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/clocks.hpp"

#include <gtest/gtest.h>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

constexpr realtime_time k_epoch{std::chrono::seconds{1'700'000'000}};

TEST(reference_clock, follows_true_time)
{
    engine eng;
    reference_clock ref{eng, {k_epoch}};
    eng.run_for(1500ms);
    EXPECT_EQ(ref.monotonic_now(), monotonic_time{1500ms});
    EXPECT_EQ(ref.realtime_now(), k_epoch + 1500ms);
    EXPECT_EQ(ref.stamp_at(true_time{1s}), (k_epoch + 1s).time_since_epoch());
    EXPECT_EQ(ref.quality().state, sync_state::synchronised);
    EXPECT_EQ(ref.quality().tai_offset_s, 37);
}

TEST(reference_clock, step_fault_applies_at_its_instant)
{
    engine eng;
    reference_clock ref{eng, {k_epoch}};
    ref.schedule_step(true_time{2s}, 250ms);
    eng.run_until(true_time{2s} - 1ns);
    EXPECT_EQ(ref.fault_offset(), 0ns);
    eng.run_until(true_time{2s});
    EXPECT_EQ(ref.fault_offset(), 250ms);
    EXPECT_EQ(ref.realtime_now(), k_epoch + 2250ms);
}

TEST(reference_clock, rate_error_accumulates_exactly)
{
    engine eng;
    reference_clock ref{eng, {k_epoch}};
    ref.schedule_rate_error(true_time{10s}, 50'000); // 50 ppm fast
    ref.schedule_rate_error(true_time{20s}, 0);
    eng.run_until(true_time{15s});
    EXPECT_EQ(ref.fault_offset(), 250us);
    eng.run_until(true_time{100s});
    EXPECT_EQ(ref.fault_offset(), 500us);
}

TEST(reference_clock, inserted_leap_second_repeats_a_second)
{
    engine eng;
    // UTC 2016-12-31 23:59:50 at true time zero.
    const realtime_time start{std::chrono::seconds{1'483'228'790}};
    reference_clock ref{eng, {start, 36}};
    ref.schedule_leap(true_time{1s}, true_time{10s}, leap_indicator::insert);
    EXPECT_EQ(ref.quality().leap, leap_indicator::none);
    eng.run_until(true_time{5s});
    EXPECT_EQ(ref.quality().leap, leap_indicator::insert);
    eng.run_until(true_time{10s} - 1ns);
    EXPECT_EQ(ref.realtime_now(), start + 10s - 1ns);
    eng.run_until(true_time{10s});
    EXPECT_EQ(ref.realtime_now(), start + 9s); // 23:59:60 is represented as 23:59:59 again
    EXPECT_EQ(ref.quality().leap, leap_indicator::none);
    EXPECT_EQ(ref.tai_minus_utc(), 37);
    EXPECT_EQ(ref.fault_offset(), 0ns);
}

TEST(reference_clock, deleted_leap_second_skips_a_second)
{
    engine eng;
    reference_clock ref{eng, {k_epoch, 37}};
    ref.schedule_leap(true_time{0s}, true_time{3s}, leap_indicator::remove);
    eng.run_until(true_time{3s});
    EXPECT_EQ(ref.realtime_now(), k_epoch + 4s);
    EXPECT_EQ(ref.tai_minus_utc(), 36);
}

TEST(oscillator_clock, reads_oscillator_at_nominal_rate)
{
    engine eng;
    oscillator_config oc;
    oc.nominal_hz = 10'000'000;
    oc.offset_ppm = 100.0;
    oscillator osc{oc};
    oscillator_clock clk{eng, osc, 5ns};
    eng.run_for(1s);
    // y is held as a multiple of 2^-48, so 100 ppm lands within one 100 ns tick of exact.
    const auto mono = clk.monotonic_now().time_since_epoch();
    EXPECT_NEAR(static_cast<double>(mono.count()), 1'000'100'005.0, 100.0);
    EXPECT_EQ(mono, nanoseconds{static_cast<int64_t>(osc.ticks_at(eng.now())) * 100 + 5});
    EXPECT_NEAR(static_cast<double>(clk.stamp_at(true_time{500ms}).count()), 500'050'005.0, 100.0);
    clk.set_realtime_offset(std::chrono::seconds{100});
    EXPECT_EQ(clk.realtime_now(), realtime_time{mono + std::chrono::seconds{100}});
}

} // namespace
} // namespace chronos::sim
