// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/clocksource/clocksource.hpp"
#include "chronos/core/arithmetic.hpp"

#include <gtest/gtest.h>

namespace chronos::clocksource
{
namespace
{

TEST(clocksource_info, resolution_rounds_up)
{
    clocksource_info i;
    i.frequency_hz = 32'768;
    EXPECT_EQ(i.resolution(), nanoseconds{30'518});
    i.frequency_hz = 1'000'000'000;
    EXPECT_EQ(i.resolution(), nanoseconds{1});
    i.frequency_hz = 3'000'000'000;
    EXPECT_EQ(i.resolution(), nanoseconds{1});
}

TEST(clocksource_info, max_observation_interval_accounts_for_fast_oscillator)
{
    clocksource_info i;
    i.frequency_hz = 1'000'000; // 1 MHz, 32-bit: 4294.967295 s nominal period
    i.width_bits = 32;
    i.frequency_tolerance_ppm = 0;
    // Even at zero tolerance the bound is strict (one extra Hz of margin).
    EXPECT_LT(i.max_observation_interval(), nanoseconds{4'294'967'295'000});
    EXPECT_GT(i.max_observation_interval(), nanoseconds{4'294'962'000'000});
    i.frequency_tolerance_ppm = 100;
    EXPECT_LT(i.max_observation_interval(), nanoseconds{4'294'967'295'000 - 400'000'000});
    i.width_bits = 24; // SysTick-like at 168 MHz
    i.frequency_hz = 168'000'000;
    EXPECT_LT(i.max_observation_interval(), std::chrono::milliseconds{100});
    EXPECT_GT(i.max_observation_interval(), std::chrono::milliseconds{99});
    i.width_bits = 64;
    EXPECT_EQ(i.max_observation_interval(), nanoseconds::max());
}

TEST(clocksource_info, max_observation_interval_rejects_extreme_freq_tolerance_overflow)
{
    clocksource_info i;
    i.width_bits = 32;
    i.frequency_hz = UINT64_MAX; // frequency_hz + 1 would wrap
    i.frequency_tolerance_ppm = 0;
    EXPECT_EQ(i.max_observation_interval(), nanoseconds::max());

    i.frequency_hz = UINT64_MAX - 1U;
    i.frequency_tolerance_ppm = 0; // +1 saturates the unsigned add check
    EXPECT_EQ(i.max_observation_interval(), nanoseconds::max());

    i.frequency_hz = UINT64_MAX / 2U;
    i.frequency_tolerance_ppm = 2'000'000; // ppm_term can be huge
    // Either a finite bound or max sentinel; must not wrap to a tiny bogus interval.
    const nanoseconds bound = i.max_observation_interval();
    EXPECT_TRUE(bound == nanoseconds::max() || bound > nanoseconds{0});
}

TEST(clocksource_info, max_observation_interval_applies_ppm_below_one_mhz)
{
    // 32768 Hz RTC with 100 ppm: (hz/1e6)*ppm used to drop the whole tolerance term.
    clocksource_info i;
    i.frequency_hz = 32'768;
    i.width_bits = 16;
    i.frequency_tolerance_ppm = 100;
    const nanoseconds published = i.max_observation_interval();

    const uint64_t true_fast =
        i.frequency_hz + (i.frequency_hz * i.frequency_tolerance_ppm) / 1'000'000U + 1U;
    const auto safe = ::chronos::core::ticks_to_ns(i.mask(), true_fast, rounding::down);
    ASSERT_TRUE(safe);
    EXPECT_EQ(published.count(), static_cast<int64_t>(safe.value()));

    // Optimistic (old) bound used only +1 Hz; it exceeds one period at true +100 ppm.
    const uint64_t old_fast = i.frequency_hz + 1U;
    const auto old_ns = ::chronos::core::ticks_to_ns(i.mask(), old_fast, rounding::down);
    ASSERT_TRUE(old_ns);
    EXPECT_LT(published.count(), static_cast<int64_t>(old_ns.value()));
}

} // namespace
} // namespace chronos::clocksource
