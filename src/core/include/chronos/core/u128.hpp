// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file u128.hpp
/// @brief Portable 128-bit unsigned arithmetic for targets without a native 128-bit type.
///
/// The portable implementation is always compiled and tested; the compiler builtin is used
/// only as an optimisation where available (define CHRONOS_PORTABLE_U128 to force portable).

#pragma once

#include <cstdint>

namespace chronos::core
{

#if defined(__SIZEOF_INT128__) && !defined(CHRONOS_PORTABLE_U128)
#define CHRONOS_HAS_NATIVE_U128 1
__extension__ using native_u128 = unsigned __int128;
#endif

/// @brief Unsigned 128-bit value as two 64-bit halves.
struct u128
{
    uint64_t hi{0};
    uint64_t lo{0};

    [[nodiscard]] constexpr bool operator==(const u128&) const noexcept = default;
};

namespace portable
{

/// @brief Full 64x64 -> 128 multiply using 32-bit partial products.
[[nodiscard]] constexpr u128 mul_64x64(uint64_t a, uint64_t b) noexcept
{
    const uint64_t a_lo = a & 0xFFFF'FFFFU;
    const uint64_t a_hi = a >> 32U;
    const uint64_t b_lo = b & 0xFFFF'FFFFU;
    const uint64_t b_hi = b >> 32U;

    const uint64_t ll = a_lo * b_lo;
    const uint64_t lh = a_lo * b_hi;
    const uint64_t hl = a_hi * b_lo;
    const uint64_t hh = a_hi * b_hi;

    const uint64_t mid = (ll >> 32U) + (lh & 0xFFFF'FFFFU) + (hl & 0xFFFF'FFFFU);
    u128 r;
    r.lo = (mid << 32U) | (ll & 0xFFFF'FFFFU);
    r.hi = hh + (lh >> 32U) + (hl >> 32U) + (mid >> 32U);
    return r;
}

/// @brief 128 / 64 -> 128 quotient by restoring shift-subtract division.
/// @param rem Receives the remainder.
/// @warning Precondition: d != 0.
[[nodiscard]] constexpr u128 div_128_64(u128 n, uint64_t d, uint64_t& rem) noexcept
{
    u128 q{};
    uint64_t r = 0;
    for (int i = 127; i >= 0; --i)
    {
        const uint64_t bit = (i >= 64) ? ((n.hi >> static_cast<unsigned>(i - 64)) & 1U)
                                       : ((n.lo >> static_cast<unsigned>(i)) & 1U);
        const bool carry = (r >> 63U) != 0U;
        r = (r << 1U) | bit;
        if (carry || r >= d)
        {
            r -= d;
            if (i >= 64)
            {
                q.hi |= (uint64_t{1} << static_cast<unsigned>(i - 64));
            }
            else
            {
                q.lo |= (uint64_t{1} << static_cast<unsigned>(i));
            }
        }
    }
    rem = r;
    return q;
}

} // namespace portable

// ── arithmetic ──────────────────────────────────────────────────

[[nodiscard]] constexpr u128 mul_64x64(uint64_t a, uint64_t b) noexcept
{
#if defined(CHRONOS_HAS_NATIVE_U128)
    const native_u128 p = static_cast<native_u128>(a) * b;
    return u128{static_cast<uint64_t>(p >> 64U), static_cast<uint64_t>(p)};
#else
    return portable::mul_64x64(a, b);
#endif
}

[[nodiscard]] constexpr u128 div_128_64(u128 n, uint64_t d, uint64_t& rem) noexcept
{
#if defined(CHRONOS_HAS_NATIVE_U128)
    const native_u128 v = (static_cast<native_u128>(n.hi) << 64U) | n.lo;
    const native_u128 q = v / d;
    rem = static_cast<uint64_t>(v % d);
    return u128{static_cast<uint64_t>(q >> 64U), static_cast<uint64_t>(q)};
#else
    return portable::div_128_64(n, d, rem);
#endif
}

[[nodiscard]] constexpr u128 add(u128 a, u128 b) noexcept
{
    u128 r;
    r.lo = a.lo + b.lo;
    r.hi = a.hi + b.hi + ((r.lo < a.lo) ? 1U : 0U);
    return r;
}

[[nodiscard]] constexpr u128 add(u128 a, uint64_t b) noexcept
{
    return add(a, u128{0, b});
}

/// @brief Logical shift right by 0..127 bits.
[[nodiscard]] constexpr u128 shr(u128 v, unsigned s) noexcept
{
    if (s == 0U)
    {
        return v;
    }
    if (s >= 64U)
    {
        return u128{0, v.hi >> (s - 64U)};
    }
    return u128{v.hi >> s, (v.lo >> s) | (v.hi << (64U - s))};
}

/// @brief Logical shift left by 0..127 bits.
[[nodiscard]] constexpr u128 shl(u128 v, unsigned s) noexcept
{
    if (s == 0U)
    {
        return v;
    }
    if (s >= 64U)
    {
        return u128{v.lo << (s - 64U), 0};
    }
    return u128{(v.hi << s) | (v.lo >> (64U - s)), v.lo << s};
}

[[nodiscard]] constexpr bool less(u128 a, u128 b) noexcept
{
    return (a.hi < b.hi) || (a.hi == b.hi && a.lo < b.lo);
}

/// @brief (a * b) >> s, saturating at UINT64_MAX when the result does not fit.
[[nodiscard]] constexpr uint64_t mul_shr_sat(uint64_t a, uint64_t b, unsigned s) noexcept
{
    const u128 r = shr(mul_64x64(a, b), s);
    return (r.hi != 0U) ? UINT64_MAX : r.lo;
}

/// @brief floor(a * b / d), with @p overflowed set when the quotient exceeds 64 bits.
[[nodiscard]] constexpr uint64_t mul_div(uint64_t a, uint64_t b, uint64_t d, uint64_t& rem,
                                         bool& overflowed) noexcept
{
    const u128 q = div_128_64(mul_64x64(a, b), d, rem);
    overflowed = q.hi != 0U;
    return q.lo;
}

} // namespace chronos::core
