// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/clocksource/clocksource.hpp"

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

} // namespace
} // namespace chronos::clocksource
