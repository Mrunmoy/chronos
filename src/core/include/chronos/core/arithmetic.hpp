// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file arithmetic.hpp
/// @brief Overflow-checked integer arithmetic, exact tick/nanosecond conversion and
///        multiply-shift scaling for hot-path counter conversion.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"
#include "chronos/core/u128.hpp"

#include <cstdint>
#include <limits>

namespace chronos::core
{

inline constexpr uint64_t k_ns_per_s = 1'000'000'000U;

// ── checked signed arithmetic ───────────────────────────────────

[[nodiscard]] constexpr bool add_overflows(int64_t a, int64_t b, int64_t& out) noexcept
{
    return __builtin_add_overflow(a, b, &out);
}

[[nodiscard]] constexpr bool sub_overflows(int64_t a, int64_t b, int64_t& out) noexcept
{
    return __builtin_sub_overflow(a, b, &out);
}

[[nodiscard]] constexpr bool mul_overflows(int64_t a, int64_t b, int64_t& out) noexcept
{
    return __builtin_mul_overflow(a, b, &out);
}

[[nodiscard]] constexpr result<nanoseconds> checked_add(nanoseconds a, nanoseconds b) noexcept
{
    int64_t r = 0;
    if (add_overflows(a.count(), b.count(), r))
    {
        return errc::overflow;
    }
    return nanoseconds{r};
}

[[nodiscard]] constexpr result<nanoseconds> checked_sub(nanoseconds a, nanoseconds b) noexcept
{
    int64_t r = 0;
    if (sub_overflows(a.count(), b.count(), r))
    {
        return errc::overflow;
    }
    return nanoseconds{r};
}

/// @brief Saturating add: clamps to the int64 range instead of wrapping.
[[nodiscard]] constexpr nanoseconds saturating_add(nanoseconds a, nanoseconds b) noexcept
{
    int64_t r = 0;
    if (add_overflows(a.count(), b.count(), r))
    {
        return (b.count() > 0) ? nanoseconds::max() : nanoseconds::min();
    }
    return nanoseconds{r};
}

/// @brief Saturating subtract: clamps to the int64 range instead of wrapping.
[[nodiscard]] constexpr nanoseconds saturating_sub(nanoseconds a, nanoseconds b) noexcept
{
    int64_t r = 0;
    if (sub_overflows(a.count(), b.count(), r))
    {
        return (b.count() < 0) ? nanoseconds::max() : nanoseconds::min();
    }
    return nanoseconds{r};
}

/// @brief base + unsigned addend, saturated to the int64 range.
///
/// Contract: @p addend is a non-negative magnitude (e.g. elapsed ns). Used by timekeeping
/// projection/accumulation so extreme durations never invoke signed overflow UB. Supported
/// range is the full int64 domain for @p base and [0, 2^64) for @p addend; results outside
/// int64 clamp to INT64_MAX / INT64_MIN (the latter only if @p base is INT64_MIN and addend
/// is 0 — positive addends never produce INT64_MIN from a greater base).
[[nodiscard]] constexpr int64_t saturating_add_u64(int64_t base, uint64_t addend) noexcept
{
    if (addend <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
    {
        int64_t r = 0;
        if (add_overflows(base, static_cast<int64_t>(addend), r))
        {
            return std::numeric_limits<int64_t>::max();
        }
        return r;
    }
    // addend > INT64_MAX. Mathematical sum exceeds int64 unless base is sufficiently negative.
    constexpr int64_t k_max = std::numeric_limits<int64_t>::max();
    constexpr int64_t k_min = std::numeric_limits<int64_t>::min();
    if (base >= 0)
    {
        return k_max;
    }
    if (base == k_min)
    {
        // k_min + addend is exactly the two's-complement sum; addend==UINT64_MAX -> k_max.
        return static_cast<int64_t>(static_cast<uint64_t>(k_min) + addend);
    }
    const uint64_t room = static_cast<uint64_t>(k_max) + static_cast<uint64_t>(-base);
    if (addend > room)
    {
        return k_max;
    }
    return static_cast<int64_t>(addend - static_cast<uint64_t>(-base));
}

/// @brief a - b for time points of one domain, saturated to the nanoseconds range (for
///        untrusted timestamps that may be arbitrarily far apart).
template <typename Domain>
[[nodiscard]] constexpr nanoseconds saturating_diff(time_point<Domain> a,
                                                    time_point<Domain> b) noexcept
{
    return saturating_sub(a.time_since_epoch(), b.time_since_epoch());
}

/// @brief t + d, saturated to the representable time-point range.
template <typename Domain>
[[nodiscard]] constexpr time_point<Domain> saturating_add(time_point<Domain> t,
                                                          nanoseconds d) noexcept
{
    return time_point<Domain>{saturating_add(t.time_since_epoch(), d)};
}

#if !defined(CHRONOS_FREESTANDING)
/// @brief Checked conversion from any std::chrono duration to nanoseconds (hosted builds).
template <typename Rep, typename Period>
[[nodiscard]] constexpr result<nanoseconds>
to_nanoseconds(std::chrono::duration<Rep, Period> d) noexcept
{
    using ratio = std::ratio_divide<Period, std::nano>;
    if constexpr (ratio::den == 1)
    {
        int64_t r = 0;
        if (mul_overflows(static_cast<int64_t>(d.count()), static_cast<int64_t>(ratio::num), r))
        {
            return errc::overflow;
        }
        return nanoseconds{r};
    }
    else
    {
        return std::chrono::duration_cast<nanoseconds>(d);
    }
}
#endif

/// @brief Divide with explicit rounding for signed numerator and positive denominator.
[[nodiscard]] constexpr int64_t div_round(int64_t n, int64_t d, rounding mode) noexcept
{
    const int64_t q = n / d;
    const int64_t r = n % d;
    if (r == 0)
    {
        return q;
    }
    switch (mode)
    {
    case rounding::toward_zero: return q;
    case rounding::down: return (n < 0) ? q - 1 : q;
    case rounding::up: return (n < 0) ? q : q + 1;
    case rounding::nearest:
    {
        const int64_t abs_r2 = (r < 0 ? -r : r);
        const bool half_or_more = abs_r2 >= (d - abs_r2);
        if (!half_or_more)
        {
            return q;
        }
        return (n < 0) ? q - 1 : q + 1;
    }
    }
    return q;
}

// ── exact tick <-> nanosecond conversion (128-bit intermediate) ──

/// @brief Exact conversion of an unsigned tick count at @p hz to nanoseconds.
[[nodiscard]] constexpr result<uint64_t> ticks_to_ns(uint64_t count, uint64_t hz,
                                                     rounding mode = rounding::toward_zero) noexcept
{
    if (hz == 0U)
    {
        return errc::invalid_argument;
    }
    uint64_t rem = 0;
    bool overflowed = false;
    uint64_t q = mul_div(count, k_ns_per_s, hz, rem, overflowed);
    if (overflowed)
    {
        return errc::overflow;
    }
    if (rem != 0U && (mode == rounding::up || (mode == rounding::nearest && rem >= hz - rem)))
    {
        if (q == UINT64_MAX)
        {
            return errc::overflow;
        }
        ++q;
    }
    return q;
}

/// @brief Exact conversion of unsigned nanoseconds to ticks at @p hz.
[[nodiscard]] constexpr result<uint64_t> ns_to_ticks(uint64_t ns, uint64_t hz,
                                                     rounding mode = rounding::up) noexcept
{
    if (hz == 0U)
    {
        return errc::invalid_argument;
    }
    uint64_t rem = 0;
    bool overflowed = false;
    uint64_t q = mul_div(ns, hz, k_ns_per_s, rem, overflowed);
    if (overflowed)
    {
        return errc::overflow;
    }
    if (rem != 0U &&
        (mode == rounding::up || (mode == rounding::nearest && rem >= k_ns_per_s - rem)))
    {
        if (q == UINT64_MAX)
        {
            return errc::overflow;
        }
        ++q;
    }
    return q;
}

// ── multiply-shift scaling ──────────────────────────────────────

/// @brief Fixed-point scale factor: out = (in * mult) >> shift.
///
/// Chosen so that any input up to @ref max_input, multiplied by mult grown by the declared
/// adjustment headroom, still fits 64 bits together with a 2^shift fractional accumulator.
struct scale
{
    uint64_t mult{0};
    uint32_t shift{0};
    uint64_t max_input{0}; ///< Largest input for the 64-bit fast path.

    [[nodiscard]] constexpr bool operator==(const scale&) const noexcept = default;
};

/// @brief Compute the most precise scale converting @p from_hz units into @p to_hz units.
/// @param max_input Largest input the fast path must handle (e.g. ticks per update interval).
/// @param headroom_ppm Permitted upward adjustment of mult (frequency discipline), in ppm.
/// @return errc::invalid_argument for zero rates, errc::out_of_range when no shift satisfies
///         the constraints (input range too wide for 64-bit products).
[[nodiscard]] constexpr result<scale> compute_scale(uint64_t from_hz, uint64_t to_hz,
                                                    uint64_t max_input,
                                                    uint32_t headroom_ppm) noexcept
{
    if (from_hz == 0U || to_hz == 0U || max_input == 0U)
    {
        return errc::invalid_argument;
    }
    for (uint32_t shift = 63U;; --shift)
    {
        // mult = round(to_hz * 2^shift / from_hz)
        const u128 num = add(shl(u128{0, to_hz}, shift), from_hz / 2U);
        uint64_t rem = 0;
        const u128 q = div_128_64(num, from_hz, rem);
        if (q.hi == 0U && q.lo != 0U)
        {
            const uint64_t mult = q.lo;
            uint64_t r2 = 0;
            bool ovf = false;
            const uint64_t grow = mul_div(mult, headroom_ppm, 1'000'000U, r2, ovf) + 1U;
            if (!ovf && mult <= UINT64_MAX - grow)
            {
                const uint64_t mult_max = mult + grow;
                const u128 product = mul_64x64(max_input, mult_max);
                const u128 limit = u128{0, UINT64_MAX - (uint64_t{1} << shift)};
                if (shift < 64U && product.hi == 0U && !less(limit, product))
                {
                    return scale{mult, shift, max_input};
                }
            }
        }
        if (shift == 0U)
        {
            break;
        }
    }
    return errc::out_of_range;
}

/// @brief (in * mult) >> shift with exact 128-bit fallback above max_input; saturates.
[[nodiscard]] constexpr uint64_t apply_scale(uint64_t in, uint64_t mult, uint32_t shift,
                                             uint64_t max_input) noexcept
{
    if (in <= max_input) [[likely]]
    {
        return (in * mult) >> shift;
    }
    return mul_shr_sat(in, mult, shift);
}

/// @brief Mask for a counter of @p width_bits (1..64).
[[nodiscard]] constexpr uint64_t counter_mask(uint32_t width_bits) noexcept
{
    return (width_bits >= 64U) ? UINT64_MAX : ((uint64_t{1} << width_bits) - 1U);
}

/// @brief Wrap-safe forward distance from @p older to @p newer for a counter of @p mask.
[[nodiscard]] constexpr uint64_t counter_delta(uint64_t newer, uint64_t older,
                                               uint64_t mask) noexcept
{
    return (newer - older) & mask;
}

} // namespace chronos::core
