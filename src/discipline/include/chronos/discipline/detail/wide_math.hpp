// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file wide_math.hpp
/// @brief Signed 128-bit intermediates for the discipline's fixed-point estimators.
///
/// Sign-magnitude representation over core::u128 so every operation is portable to targets
/// without a native 128-bit type (Cortex-M0+). Only the handful of operations the servo,
/// slewer and error-bound code need are provided. Division rounds half away from zero, which
/// is what tools/refgen/discipline_servo_model.py reproduces.

#pragma once

#include "chronos/core/u128.hpp"

#include <cstdint>

namespace chronos::discipline::detail
{

/// @brief Signed 128-bit value (sign-magnitude). Zero is always non-negative.
struct wide
{
    bool negative{false};
    core::u128 magnitude{};
};

[[nodiscard]] constexpr uint64_t magnitude_of(int64_t v) noexcept
{
    return (v < 0) ? (~static_cast<uint64_t>(v) + 1U) : static_cast<uint64_t>(v);
}

[[nodiscard]] constexpr bool is_zero(const wide& w) noexcept
{
    return w.magnitude.hi == 0U && w.magnitude.lo == 0U;
}

[[nodiscard]] constexpr wide make_wide(int64_t v) noexcept
{
    return wide{v < 0, core::u128{0, magnitude_of(v)}};
}

/// @brief Exact product of two int64 values.
[[nodiscard]] constexpr wide mul(int64_t a, int64_t b) noexcept
{
    wide r{(a < 0) != (b < 0), core::mul_64x64(magnitude_of(a), magnitude_of(b))};
    if (is_zero(r))
    {
        r.negative = false;
    }
    return r;
}

/// @brief Product of a wide value and an unsigned 64-bit factor.
/// @warning Precondition: the true product fits in 128 bits (callers bound their inputs).
[[nodiscard]] constexpr wide mul(const wide& a, uint64_t b) noexcept
{
    const core::u128 lo = core::mul_64x64(a.magnitude.lo, b);
    const core::u128 hi = core::mul_64x64(a.magnitude.hi, b);
    wide r{a.negative, core::u128{lo.hi + hi.lo, lo.lo}};
    if (is_zero(r))
    {
        r.negative = false;
    }
    return r;
}

[[nodiscard]] constexpr core::u128 sub_magnitude(core::u128 a, core::u128 b) noexcept
{
    core::u128 r;
    r.lo = a.lo - b.lo;
    r.hi = a.hi - b.hi - ((a.lo < b.lo) ? 1U : 0U);
    return r;
}

[[nodiscard]] constexpr wide add(const wide& a, const wide& b) noexcept
{
    if (a.negative == b.negative)
    {
        return wide{a.negative, core::add(a.magnitude, b.magnitude)};
    }
    if (core::less(a.magnitude, b.magnitude))
    {
        return wide{b.negative, sub_magnitude(b.magnitude, a.magnitude)};
    }
    wide r{a.negative, sub_magnitude(a.magnitude, b.magnitude)};
    if (is_zero(r))
    {
        r.negative = false;
    }
    return r;
}

[[nodiscard]] constexpr wide negate(const wide& a) noexcept
{
    return is_zero(a) ? a : wide{!a.negative, a.magnitude};
}

[[nodiscard]] constexpr wide sub(const wide& a, const wide& b) noexcept
{
    return add(a, negate(b));
}

/// @brief round(n / d) with halves rounded away from zero, saturated to int64.
/// @warning Precondition: d > 0.
[[nodiscard]] constexpr int64_t div_nearest(const wide& n, uint64_t d) noexcept
{
    uint64_t rem = 0;
    core::u128 q = core::div_128_64(n.magnitude, d, rem);
    if (rem >= d - rem)
    {
        q = core::add(q, uint64_t{1});
    }
    if (q.hi != 0U || q.lo > static_cast<uint64_t>(INT64_MAX))
    {
        return n.negative ? INT64_MIN : INT64_MAX;
    }
    const auto v = static_cast<int64_t>(q.lo);
    return n.negative ? -v : v;
}

/// @brief round(a * b / d) for int64 operands, saturated to int64.
[[nodiscard]] constexpr int64_t mul_div_nearest(int64_t a, int64_t b, uint64_t d) noexcept
{
    return div_nearest(mul(a, b), d);
}

/// @brief Clamp @p v to [-limit, +limit] (limit >= 0).
[[nodiscard]] constexpr int64_t clamp_symmetric(int64_t v, int64_t limit) noexcept
{
    if (v > limit)
    {
        return limit;
    }
    if (v < -limit)
    {
        return -limit;
    }
    return v;
}

[[nodiscard]] constexpr int64_t abs_sat(int64_t v) noexcept
{
    if (v == INT64_MIN)
    {
        return INT64_MAX;
    }
    return (v < 0) ? -v : v;
}

[[nodiscard]] constexpr int64_t add_sat(int64_t a, int64_t b) noexcept
{
    if (b > 0 && a > INT64_MAX - b)
    {
        return INT64_MAX;
    }
    if (b < 0 && a < INT64_MIN - b)
    {
        return INT64_MIN;
    }
    return a + b;
}

} // namespace chronos::discipline::detail
