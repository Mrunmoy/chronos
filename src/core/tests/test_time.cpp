// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"

#include <gtest/gtest.h>

#include <type_traits>

namespace chronos
{
namespace
{

template <typename A, typename B>
concept subtractable = requires(A a, B b) { a - b; };

// Domain separation is a compile-time property.
static_assert(subtractable<monotonic_time, monotonic_time>);
static_assert(!subtractable<monotonic_time, realtime_time>);
static_assert(!subtractable<raw_monotonic_time, monotonic_time>);
static_assert(!subtractable<tai_time, realtime_time>);
static_assert(!std::is_convertible_v<monotonic_time, realtime_time>);
static_assert(monotonic_domain::is_steady && !realtime_domain::is_steady);
static_assert(sizeof(nanoseconds) == 8);

TEST(time, frequency_offset_scaling)
{
    const frequency_offset f = frequency_offset::from_ppb(-1500);
    EXPECT_EQ(f.ppb(), -1500);
    EXPECT_EQ(f.scaled_ppb, -1500 * 65536);
    EXPECT_LT(f, frequency_offset{});
}

TEST(time, result_value_and_error)
{
    const result<int> good = 42;
    const result<int> bad = errc::timeout;
    EXPECT_TRUE(good.has_value());
    EXPECT_EQ(good.value(), 42);
    EXPECT_FALSE(bad);
    EXPECT_EQ(bad.error(), errc::timeout);
    EXPECT_EQ(bad.value_or(7), 7);
    EXPECT_TRUE(ok(errc::ok));
}

TEST(time, quality_defaults_are_untrustworthy)
{
    const clock_quality q{};
    EXPECT_EQ(q.state, sync_state::uninitialised);
    EXPECT_EQ(q.trust, trust_level::untrusted);
    EXPECT_EQ(q.stratum, 16);
    EXPECT_EQ(q.max_error, nanoseconds::max());
    EXPECT_FALSE(q.tai_offset_valid);
}

} // namespace
} // namespace chronos
