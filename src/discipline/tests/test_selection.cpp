// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/intersection.hpp"
#include "chronos/discipline/outlier_filter.hpp"

#include <gtest/gtest.h>

#include <array>
#include <random>

namespace chronos::discipline
{
namespace
{

// ── median / MAD gate ───────────────────────────────────────────

TEST(outlier_filter, median_of_odd_and_even_sets)
{
    std::array<int64_t, 5> odd{5, -1, 3, 9, 0};
    EXPECT_EQ(outlier_filter::median_of(odd.data(), 5), 3);
    std::array<int64_t, 4> even{4, 1, 2, 3};
    EXPECT_EQ(outlier_filter::median_of(even.data(), 4), 2); // floor(2.5)
    std::array<int64_t, 2> neg{-3, 0};
    EXPECT_EQ(outlier_filter::median_of(neg.data(), 2), -2); // floor(-1.5)
    std::array<int64_t, 2> big{INT64_MAX, INT64_MAX - 2};
    EXPECT_EQ(outlier_filter::median_of(big.data(), 2), INT64_MAX - 1);
}

TEST(outlier_filter, passes_everything_until_three_samples)
{
    outlier_filter f;
    EXPECT_FALSE(f.judge_and_insert(0, 0, 5).outlier);
    EXPECT_FALSE(f.judge_and_insert(1'000'000'000, 0, 5).outlier);
    EXPECT_FALSE(f.judge_and_insert(-7, 0, 5).outlier);
    EXPECT_EQ(f.size(), 3U);
}

TEST(outlier_filter, gaussian_noise_is_rarely_rejected)
{
    outlier_filter f;
    std::mt19937_64 rng(3);
    std::normal_distribution<double> noise(0.0, 1000.0);
    int rejected = 0;
    for (int i = 0; i < 10'000; ++i)
    {
        rejected += f.judge_and_insert(static_cast<int64_t>(noise(rng)), 0, 8).outlier ? 1 : 0;
    }
    EXPECT_LT(rejected, 200); // < 2 % at the default 8 MAD gate
}

TEST(outlier_filter, rejects_a_spike_and_accepts_a_persistent_change)
{
    outlier_filter f;
    for (int64_t v : {10, -20, 5, 0, 15, -5, 20, -10})
    {
        (void)f.judge_and_insert(v, 0, 5).outlier;
    }
    // Single 1 ms spike against ~10 ns scatter.
    EXPECT_TRUE(f.judge_and_insert(1'000'000, 0, 5).outlier);
    EXPECT_FALSE(f.judge_and_insert(3, 0, 5).outlier);
    // Genuine step of the reference by 1 ms: rejected at first, accepted once it dominates.
    int rejected = 0;
    bool accepted = false;
    for (int64_t v : {1'000'010, 999'990, 1'000'005, 999'995, 1'000'000, 1'000'002})
    {
        if (f.judge_and_insert(v, 0, 5).outlier)
        {
            ++rejected;
        }
        else
        {
            accepted = true;
            break;
        }
    }
    EXPECT_TRUE(accepted);
    EXPECT_GE(rejected, 2);
    EXPECT_LE(rejected, 4);
}

TEST(outlier_filter, floor_prevents_rejection_inside_the_stated_error)
{
    outlier_filter f;
    for (int i = 0; i < 8; ++i)
    {
        (void)f.judge_and_insert(100, 0, 5).outlier;
    }
    EXPECT_TRUE(f.judge_and_insert(150, 0, 5).outlier);
    EXPECT_FALSE(f.judge_and_insert(150, 60, 5).outlier);
}

// ── interval intersection ───────────────────────────────────────

TEST(intersection, single_interval_is_a_majority)
{
    const std::array<offset_interval, 1> iv{{{-5, 5}}};
    const auto r = intersect(iv);
    EXPECT_EQ(r.count, 1U);
    EXPECT_TRUE(r.majority(1));
}

TEST(intersection, isolates_one_falseticker_among_three)
{
    const std::array<offset_interval, 3> iv{{{-10, 10}, {-2, 20}, {500, 520}}};
    const auto r = intersect(iv);
    EXPECT_EQ(r.count, 2U);
    EXPECT_TRUE(r.majority(3));
    EXPECT_TRUE(iv[0].contains(r.point));
    EXPECT_TRUE(iv[1].contains(r.point));
    EXPECT_FALSE(iv[2].contains(r.point));
    EXPECT_EQ(r.low, -2);
    EXPECT_EQ(r.high, 10);
}

TEST(intersection, two_disjoint_references_have_no_majority)
{
    const std::array<offset_interval, 2> iv{{{0, 10}, {100, 110}}};
    const auto r = intersect(iv);
    EXPECT_EQ(r.count, 1U);
    EXPECT_TRUE(r.ambiguous);
    EXPECT_FALSE(r.majority(2));
}

TEST(intersection, two_overlapping_references_agree)
{
    const std::array<offset_interval, 2> iv{{{0, 10}, {5, 110}}};
    EXPECT_TRUE(intersect(iv).majority(2));
}

TEST(intersection, chained_overlaps_without_common_point_are_ambiguous)
{
    const std::array<offset_interval, 3> iv{{{0, 10}, {5, 15}, {12, 20}}};
    const auto r = intersect(iv);
    EXPECT_EQ(r.count, 2U);
    EXPECT_FALSE(r.majority(3));
}

TEST(intersection, empty_input)
{
    EXPECT_EQ(intersect(std::span<const offset_interval>{}).count, 0U);
}

} // namespace
} // namespace chronos::discipline
