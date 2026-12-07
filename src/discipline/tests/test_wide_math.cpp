// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/detail/wide_math.hpp"

#include <gtest/gtest.h>

namespace chronos::discipline::detail
{
namespace
{

TEST(wide_math, div_nearest_rounds_half_away_from_zero)
{
    EXPECT_EQ(mul_div_nearest(5, 1, 2), 3);
    EXPECT_EQ(mul_div_nearest(-5, 1, 2), -3);
    EXPECT_EQ(mul_div_nearest(4, 1, 3), 1);
    EXPECT_EQ(mul_div_nearest(-4, 1, 3), -1);
    EXPECT_EQ(mul_div_nearest(0, -7, 3), 0);
}

TEST(wide_math, products_beyond_64_bits_are_exact)
{
    // (2^62 * 3) / 6 = 2^61
    EXPECT_EQ(mul_div_nearest(int64_t{1} << 62, 3, 6), int64_t{1} << 61);
    EXPECT_EQ(mul_div_nearest(-(int64_t{1} << 62), 3, 6), -(int64_t{1} << 61));
    EXPECT_EQ(mul_div_nearest(INT64_MAX, INT64_MAX, 1), INT64_MAX);
    EXPECT_EQ(mul_div_nearest(INT64_MIN, 2, 1), INT64_MIN);
}

TEST(wide_math, signed_add_and_sub)
{
    const wide a = mul(int64_t{1} << 40, int64_t{1} << 40); // 2^80
    const wide b = mul(-(int64_t{1} << 40), (int64_t{1} << 40) + 1);
    const wide s = add(a, b); // -2^40
    EXPECT_TRUE(s.negative);
    EXPECT_EQ(div_nearest(s, 1), -(int64_t{1} << 40));
    EXPECT_TRUE(is_zero(sub(a, a)));
    EXPECT_FALSE(sub(a, a).negative);
    EXPECT_EQ(div_nearest(mul(make_wide(-3), 1000U), 7), -429);
}

TEST(wide_math, saturating_helpers)
{
    EXPECT_EQ(add_sat(INT64_MAX, 1), INT64_MAX);
    EXPECT_EQ(add_sat(INT64_MIN, -1), INT64_MIN);
    EXPECT_EQ(abs_sat(INT64_MIN), INT64_MAX);
    EXPECT_EQ(clamp_symmetric(-10, 4), -4);
}

} // namespace
} // namespace chronos::discipline::detail
