// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/clocksource/counter_extender.hpp"

#include <gtest/gtest.h>

#include <random>

namespace chronos::clocksource
{
namespace
{

TEST(software_extender, extends_across_many_wraps)
{
    software_extender ext(16);
    std::mt19937_64 rng(7);
    uint64_t truth = 0;
    for (int i = 0; i < 100'000; ++i)
    {
        truth += rng() % 0xFFFFU; // strictly less than one period per observation
        ASSERT_EQ(ext.extend(truth & 0xFFFFU), truth);
    }
    EXPECT_GT(truth, uint64_t{1} << 30);
}

TEST(software_extender, gap_of_a_full_period_is_undetectable)
{
    // Documents the physical limit: a gap of exactly one period looks like no time passed.
    software_extender ext(8);
    EXPECT_EQ(ext.extend(10), 10U);
    EXPECT_EQ(ext.extend(10 + 256), 10U);
}

// Fake counter hardware whose wrap and ISR can be sequenced explicitly.
class fake_hw final : public overflow_counter_hw
{
public:
    [[nodiscard]] uint32_t read_low() const noexcept override
    {
        return static_cast<uint32_t>(count & mask);
    }
    [[nodiscard]] bool overflow_pending() const noexcept override
    {
        return pending;
    }

    uint64_t count{0};
    uint64_t mask{0xFFFF};
    bool pending{false};
};

TEST(overflow_extender, resolves_pending_overflow_race)
{
    fake_hw hw;
    overflow_extender ext(hw, 16);
    hw.count = 0xFFF0;
    EXPECT_EQ(ext.read(), 0xFFF0U);

    // Counter wraps; ISR has not run yet: the pending flag must be accounted for.
    hw.count = 0x1'0005;
    hw.pending = true;
    EXPECT_EQ(ext.read(), 0x1'0005U);

    // Overflow flagged but low value still large (read raced just before wrap edge).
    hw.count = 0xFFFE;
    EXPECT_EQ(ext.read(), 0xFFFEU);

    // ISR runs: increments, then clears the flag.
    hw.count = 0x1'0010;
    ext.on_overflow();
    hw.pending = false;
    EXPECT_EQ(ext.read(), 0x1'0010U);
}

TEST(overflow_extender, randomised_sequence_with_delayed_isr)
{
    fake_hw hw;
    overflow_extender ext(hw, 16);
    std::mt19937 rng(11);
    uint64_t serviced_periods = 0;
    for (int i = 0; i < 200'000; ++i)
    {
        hw.count += rng() % 0x3000U;
        const uint64_t actual_periods = hw.count >> 16U;
        // ISR is delayed by a random amount but always runs within half a period of the wrap
        // (the documented precondition): forced before the low value reaches 2^(w-1) = 0x8000.
        const bool isr_runs = (rng() % 3U) == 0U || (hw.count & 0xFFFFU) >= 0x8000U;
        hw.pending = actual_periods > serviced_periods;
        if (hw.pending && isr_runs)
        {
            ext.on_overflow();
            ++serviced_periods;
            hw.pending = actual_periods > serviced_periods;
        }
        ASSERT_LE(actual_periods - serviced_periods, 1U);
        ASSERT_EQ(ext.read(), hw.count) << "step " << i;
    }
}

TEST(overflow_extender, isr_delayed_past_half_period_reads_one_period_behind)
{
    // Documents the precondition: with the overflow still pending once the low value has
    // reached the half-period point, the reader cannot tell "wrapped, ISR late" from "read just
    // before the wrap", and resolves it as the latter.
    fake_hw hw;
    overflow_extender ext(hw, 16);
    hw.count = 0x1'7FFE;
    hw.pending = true;
    EXPECT_EQ(ext.read(), 0x1'7FFEU); // still within half a period: resolved correctly
    hw.count = 0x1'7FFF;
    hw.pending = true;
    EXPECT_EQ(ext.read(), 0x1'7FFFU); // last lower-half tick still after the wrap
    hw.count = 0x1'8000;
    EXPECT_EQ(ext.read(), 0x8000U); // at half-period point: one period behind
}

TEST(overflow_extender, width_one_pending_wrap_at_low_zero_is_applied)
{
    fake_hw hw;
    overflow_extender ext(hw, 1);
    hw.count = 0; // after wrap of a 1-bit counter
    hw.pending = true;
    EXPECT_EQ(ext.read(), 2U); // periods=1, low=0
}

} // namespace
} // namespace chronos::clocksource
