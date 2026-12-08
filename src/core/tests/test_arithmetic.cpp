// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/arithmetic.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <utility>

namespace chronos::core
{
namespace
{

struct conversion_vector
{
    uint64_t input;
    uint64_t hz;
    rounding mode;
    uint64_t expected;
    bool overflow;
};

#include "arith_vectors.inc"

TEST(arithmetic, ticks_to_ns_matches_exact_reference)
{
    for (const conversion_vector& v : k_ticks_to_ns_vectors)
    {
        const result<uint64_t> r = ticks_to_ns(v.input, v.hz, v.mode);
        if (v.overflow)
        {
            ASSERT_EQ(r.error(), errc::overflow) << v.input << " @ " << v.hz;
        }
        else
        {
            ASSERT_TRUE(r.has_value()) << v.input << " @ " << v.hz;
            ASSERT_EQ(r.value(), v.expected)
                << v.input << " @ " << v.hz << " mode " << static_cast<int>(v.mode);
        }
    }
}

TEST(arithmetic, ns_to_ticks_matches_exact_reference)
{
    for (const conversion_vector& v : k_ns_to_ticks_vectors)
    {
        const result<uint64_t> r = ns_to_ticks(v.input, v.hz, v.mode);
        if (v.overflow)
        {
            ASSERT_EQ(r.error(), errc::overflow);
        }
        else
        {
            ASSERT_TRUE(r.has_value());
            ASSERT_EQ(r.value(), v.expected)
                << v.input << " @ " << v.hz << " mode " << static_cast<int>(v.mode);
        }
    }
}

TEST(arithmetic, zero_rate_is_rejected)
{
    EXPECT_EQ(ticks_to_ns(1, 0).error(), errc::invalid_argument);
    EXPECT_EQ(ns_to_ticks(1, 0).error(), errc::invalid_argument);
    EXPECT_EQ(compute_scale(0, 1, 1, 0).error(), errc::invalid_argument);
}

TEST(arithmetic, checked_and_saturating)
{
    EXPECT_EQ(checked_add(nanoseconds::max(), nanoseconds{1}).error(), errc::overflow);
    EXPECT_EQ(checked_sub(nanoseconds::min(), nanoseconds{1}).error(), errc::overflow);
    EXPECT_EQ(checked_add(nanoseconds{2}, nanoseconds{3}).value(), nanoseconds{5});
    EXPECT_EQ(saturating_add(nanoseconds::max(), nanoseconds{1}), nanoseconds::max());
    EXPECT_EQ(saturating_add(nanoseconds::min(), nanoseconds{-1}), nanoseconds::min());
    EXPECT_EQ(to_nanoseconds(std::chrono::hours{1}).value(), nanoseconds{3'600'000'000'000});
    EXPECT_EQ(to_nanoseconds(std::chrono::duration<int64_t>{INT64_MAX}).error(), errc::overflow);
}

// Accelerated boundary model: compare saturating_add_u64 against an independent __int128 oracle.
TEST(arithmetic, saturating_add_u64_matches_i128_oracle_at_boundaries)
{
    __extension__ using i128 = __int128;
    const auto oracle = [](int64_t base, uint64_t add) -> int64_t {
        const i128 sum = static_cast<i128>(base) + static_cast<i128>(add);
        if (sum > INT64_MAX)
        {
            return INT64_MAX;
        }
        if (sum < INT64_MIN)
        {
            return INT64_MIN;
        }
        return static_cast<int64_t>(sum);
    };
    const std::pair<int64_t, uint64_t> cases[] = {
        {0, 0},
        {INT64_MAX, 0},
        {INT64_MAX, 1},
        {INT64_MAX - 5, 10},
        {INT64_MIN, 0},
        {INT64_MIN, 1},
        {INT64_MIN, UINT64_MAX},
        {-1, UINT64_MAX},
        {-100, static_cast<uint64_t>(INT64_MAX) + 50U},
        {100, static_cast<uint64_t>(INT64_MAX)},
    };
    for (const auto& c : cases)
    {
        EXPECT_EQ(saturating_add_u64(c.first, c.second), oracle(c.first, c.second))
            << "base=" << c.first << " add=" << c.second;
    }
    static_assert(saturating_add_u64(INT64_MAX, 1) == INT64_MAX);
    static_assert(saturating_add_u64(0, 42) == 42);
}

TEST(arithmetic, saturating_sub_and_time_point_helpers)
{
    EXPECT_EQ(saturating_sub(nanoseconds{5}, nanoseconds{7}), nanoseconds{-2});
    EXPECT_EQ(saturating_sub(nanoseconds::max(), nanoseconds{-1}), nanoseconds::max());
    EXPECT_EQ(saturating_sub(nanoseconds::min(), nanoseconds{1}), nanoseconds::min());
    EXPECT_EQ(saturating_sub(nanoseconds{0}, nanoseconds::min()), nanoseconds::max());
    EXPECT_EQ(saturating_sub(nanoseconds{-1}, nanoseconds::min()), nanoseconds::max());

    const monotonic_time lo{nanoseconds::min()};
    const monotonic_time hi{nanoseconds::max()};
    constexpr monotonic_time a{nanoseconds{100}};
    EXPECT_EQ(saturating_diff(a, monotonic_time{nanoseconds{40}}), nanoseconds{60});
    EXPECT_EQ(saturating_diff(hi, lo), nanoseconds::max());
    EXPECT_EQ(saturating_diff(lo, hi), nanoseconds::min());
    EXPECT_EQ(saturating_add(a, nanoseconds{-30}), monotonic_time{nanoseconds{70}});
    EXPECT_EQ(saturating_add(hi, nanoseconds{1}), hi);
    EXPECT_EQ(saturating_add(lo, nanoseconds{-1}), lo);
    static_assert(saturating_diff(a, a) == nanoseconds{0});
}

TEST(arithmetic, div_round_all_modes_signed)
{
    EXPECT_EQ(div_round(7, 2, rounding::toward_zero), 3);
    EXPECT_EQ(div_round(-7, 2, rounding::toward_zero), -3);
    EXPECT_EQ(div_round(-7, 2, rounding::down), -4);
    EXPECT_EQ(div_round(-7, 2, rounding::up), -3);
    EXPECT_EQ(div_round(7, 2, rounding::up), 4);
    EXPECT_EQ(div_round(7, 2, rounding::nearest), 4);
    EXPECT_EQ(div_round(-7, 2, rounding::nearest), -4);
    EXPECT_EQ(div_round(5, 3, rounding::nearest), 2);
    EXPECT_EQ(div_round(4, 3, rounding::nearest), 1);
    EXPECT_EQ(div_round(-4, 3, rounding::nearest), -1);
    EXPECT_EQ(div_round(6, 3, rounding::up), 2);
}

TEST(arithmetic, counter_delta_wraps)
{
    const uint64_t m24 = counter_mask(24);
    EXPECT_EQ(m24, 0xFF'FFFFU);
    EXPECT_EQ(counter_delta(5, 0xFF'FFFE, m24), 7U);
    EXPECT_EQ(counter_delta(0, 0, m24), 0U);
    EXPECT_EQ(counter_mask(64), UINT64_MAX);
    EXPECT_EQ(counter_delta(1, UINT64_MAX, UINT64_MAX), 2U);
}

// Property: for every input up to max_input the scaled result differs from the exact
// conversion by at most the representational error of mult plus one unit of truncation.
TEST(arithmetic, compute_scale_error_bound_property)
{
    std::mt19937_64 rng(0xC0FFEEU);
    const uint64_t rates[] = {32'768U, 1'000'000U, 24'000'000U, 168'000'000U, 1'000'000'000U,
                              3'000'000'000U, 19'200'000U};
    for (const uint64_t hz : rates)
    {
        const uint64_t max_input = hz * 4U; // four seconds of ticks
        const result<scale> sc = compute_scale(hz, k_ns_per_s, max_input, 500);
        ASSERT_TRUE(sc.has_value()) << hz;
        const scale s = sc.value();
        ASSERT_LT(s.shift, 64U);
        // Headroom: input * (mult + 500 ppm) + 2^shift fits in 64 bits.
        const u128 worst = add(mul_64x64(max_input, s.mult + s.mult / 2000U + 1U),
                               uint64_t{1} << s.shift);
        ASSERT_EQ(worst.hi, 0U);
        for (int i = 0; i < 20'000; ++i)
        {
            const uint64_t in = rng() % (max_input + 1U);
            const uint64_t got = apply_scale(in, s.mult, s.shift, s.max_input);
            const uint64_t exact = ticks_to_ns(in, hz).value();
            // |mult/2^shift - 1e9/hz| <= 0.5 / 2^shift, so error <= in / 2^(shift+1) + 1.
            const uint64_t bound = (in >> (s.shift + 1U)) + 1U;
            const uint64_t err = got > exact ? got - exact : exact - got;
            ASSERT_LE(err, bound) << "hz=" << hz << " in=" << in;
        }
        // The slow path beyond max_input agrees with the 128-bit product.
        const uint64_t big = max_input * 1000U;
        EXPECT_EQ(apply_scale(big, s.mult, s.shift, s.max_input),
                  mul_shr_sat(big, s.mult, s.shift));
    }
}

TEST(arithmetic, compute_scale_rejects_impossible_range)
{
    EXPECT_EQ(compute_scale(1, k_ns_per_s, UINT64_MAX, 500).error(), errc::out_of_range);
}

} // namespace
} // namespace chronos::core
