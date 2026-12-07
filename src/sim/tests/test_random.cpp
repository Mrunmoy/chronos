// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/random.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <limits>

#include "sim_vectors.hpp"


namespace chronos::sim
{
namespace
{

using namespace refvec;

TEST(rng, matches_reference_xoshiro256starstar)
{
    for (const auto& v : k_rng_vectors)
    {
        rng g = v.derived ? rng{v.seed, v.stream} : rng{v.seed};
        for (uint64_t expected : v.outputs)
        {
            ASSERT_EQ(g.next(), expected) << "seed " << v.seed;
        }
    }
}

TEST(rng, below_matches_reference_and_is_in_range)
{
    for (const auto& v : k_below_vectors)
    {
        rng g{v.seed};
        for (uint64_t expected : v.outputs)
        {
            const uint64_t got = g.below(v.n);
            ASSERT_EQ(got, expected);
            ASSERT_LT(got, v.n);
        }
    }
}

TEST(rng, uniform01_matches_reference_bit_for_bit)
{
    for (const auto& v : k_uniform_vectors)
    {
        rng g{v.seed};
        for (double expected : v.outputs)
        {
            const double got = g.uniform01();
            ASSERT_EQ(got, expected);
            ASSERT_GE(got, 0.0);
            ASSERT_LT(got, 1.0);
        }
    }
}

TEST(det_log, within_two_ulp_of_correctly_rounded_reference)
{
    for (const auto& v : k_log_vectors)
    {
        const double got = det_log(v.x);
        const double ulp = std::nextafter(std::fabs(v.expected), std::numeric_limits<double>::infinity()) -
                           std::fabs(v.expected);
        const double tol = v.expected == 0.0 ? 0.0 : 2.0 * ulp;
        EXPECT_NEAR(got, v.expected, tol) << "x=" << v.x;
    }
}

TEST(det_log, exact_at_one)
{
    EXPECT_EQ(det_log(1.0), 0.0);
}

TEST(rng, normal_matches_reference_transform)
{
    for (const auto& v : k_normal_vectors)
    {
        rng g{v.seed};
        for (double expected : v.outputs)
        {
            EXPECT_NEAR(g.normal(v.mean, v.sd), expected, 1e-13 * (std::fabs(expected) + v.sd));
        }
    }
}

TEST(rng, exponential_matches_reference_transform)
{
    for (const auto& v : k_exponential_vectors)
    {
        rng g{v.seed};
        for (double expected : v.outputs)
        {
            EXPECT_NEAR(g.exponential(v.mean), expected, 1e-13 * expected);
        }
    }
}

TEST(rng, normal_moments_for_fixed_seed)
{
    rng g{2026};
    constexpr int k_n = 200'000;
    double sum = 0.0;
    double sum2 = 0.0;
    for (int i = 0; i < k_n; ++i)
    {
        const double x = g.normal(3.0, 2.0);
        sum += x;
        sum2 += x * x;
    }
    const double mean = sum / k_n;
    const double var = sum2 / k_n - mean * mean;
    EXPECT_NEAR(mean, 3.0, 0.02);
    EXPECT_NEAR(std::sqrt(var), 2.0, 0.02);
}

TEST(rng, bernoulli_consumes_one_output_regardless_of_p)
{
    rng a{9};
    rng b{9};
    (void)a.bernoulli(0.0);
    (void)b.bernoulli(1.0);
    EXPECT_EQ(a.next(), b.next());
}

TEST(rng, streams_are_independent_and_reproducible)
{
    rng a{100, 1};
    rng b{100, 2};
    rng c{100, 1};
    EXPECT_NE(a.next(), b.next());
    (void)c.next();
    EXPECT_EQ(a.next(), c.next());
}

TEST(round_to_i64, halves_away_from_zero)
{
    EXPECT_EQ(round_to_i64(2.5), 3);
    EXPECT_EQ(round_to_i64(-2.5), -3);
    EXPECT_EQ(round_to_i64(0.49999999999999994), 0);
    EXPECT_EQ(round_to_i64(-0.49999999999999994), 0);
    EXPECT_EQ(round_to_i64(4503599627370497.0), 4503599627370497);
}

} // namespace
} // namespace chronos::sim
