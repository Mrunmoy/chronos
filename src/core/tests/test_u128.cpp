// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/u128.hpp"

#include <gtest/gtest.h>

#include <random>

namespace chronos::core
{
namespace
{

TEST(u128, portable_mul_matches_known_values)
{
    EXPECT_EQ(portable::mul_64x64(0, UINT64_MAX), (u128{0, 0}));
    EXPECT_EQ(portable::mul_64x64(UINT64_MAX, UINT64_MAX), (u128{UINT64_MAX - 1, 1}));
    EXPECT_EQ(portable::mul_64x64(uint64_t{1} << 32, uint64_t{1} << 32), (u128{1, 0}));
    EXPECT_EQ(portable::mul_64x64(0xFFFF'FFFFU, 0xFFFF'FFFFU), (u128{0, 0xFFFF'FFFE'0000'0001ULL}));
}

TEST(u128, portable_div_matches_known_values)
{
    uint64_t rem = 0;
    EXPECT_EQ(portable::div_128_64(u128{1, 0}, 2, rem), (u128{0, uint64_t{1} << 63}));
    EXPECT_EQ(rem, 0U);
    EXPECT_EQ(portable::div_128_64(u128{UINT64_MAX, UINT64_MAX}, UINT64_MAX, rem),
              (u128{1, 1}));
    EXPECT_EQ(rem, 0U);
    EXPECT_EQ(portable::div_128_64(u128{0, 7}, 3, rem), (u128{0, 2}));
    EXPECT_EQ(rem, 1U);
    // Divisor with the top bit set exercises the carry branch.
    EXPECT_EQ(portable::div_128_64(u128{0x8000'0000'0000'0000ULL, 0}, 0x8000'0000'0000'0001ULL, rem).lo,
              0xFFFF'FFFF'FFFF'FFFEULL);
}

#if defined(__SIZEOF_INT128__)
__extension__ using test_u128 = unsigned __int128;
TEST(u128, portable_matches_native_randomised)
{
    std::mt19937_64 rng(0x5EED'0001U);
    for (int i = 0; i < 200'000; ++i)
    {
        const uint64_t a = rng() >> (rng() % 64U);
        const uint64_t b = rng() >> (rng() % 64U);
        const test_u128 p = static_cast<test_u128>(a) * b;
        const u128 r = portable::mul_64x64(a, b);
        ASSERT_EQ(r.hi, static_cast<uint64_t>(p >> 64U));
        ASSERT_EQ(r.lo, static_cast<uint64_t>(p));

        const uint64_t d = (rng() >> (rng() % 64U)) | 1U;
        uint64_t rem = 0;
        const u128 q = portable::div_128_64(r, d, rem);
        ASSERT_EQ(q.hi, static_cast<uint64_t>((p / d) >> 64U));
        ASSERT_EQ(q.lo, static_cast<uint64_t>(p / d));
        ASSERT_EQ(rem, static_cast<uint64_t>(p % d));
    }
}
#endif

TEST(u128, shifts_and_compare)
{
    const u128 v{0x0123'4567'89AB'CDEFULL, 0xFEDC'BA98'7654'3210ULL};
    EXPECT_EQ(shr(v, 0), v);
    EXPECT_EQ(shr(v, 64), (u128{0, v.hi}));
    EXPECT_EQ(shr(v, 4), (u128{0x0012'3456'789A'BCDEULL, 0xFFED'CBA9'8765'4321ULL}));
    EXPECT_EQ(shl(shr(v, 68), 68), (u128{v.hi & ~0xFULL, 0}));
    EXPECT_TRUE(less(u128{0, UINT64_MAX}, u128{1, 0}));
    EXPECT_FALSE(less(v, v));
    EXPECT_EQ(add(u128{0, UINT64_MAX}, 1U), (u128{1, 0}));
    EXPECT_EQ(mul_shr_sat(UINT64_MAX, UINT64_MAX, 32), UINT64_MAX);
    EXPECT_EQ(mul_shr_sat(uint64_t{1} << 40, uint64_t{1} << 40, 64), uint64_t{1} << 16);
}

static_assert(portable::mul_64x64(3, 5) == u128{0, 15});

} // namespace
} // namespace chronos::core
