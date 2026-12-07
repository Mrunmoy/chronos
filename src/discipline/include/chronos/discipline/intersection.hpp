// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file intersection.hpp
/// @brief Marzullo-style interval intersection for falseticker detection across references.
///
/// Each reference contributes the interval [offset - bound, offset + bound] that must contain
/// the true offset if the reference is correct (a "truechimer"). The point covered by the most
/// intervals identifies the largest mutually consistent group; references whose interval
/// misses it are falsetickers. This is the agreement test of RFC 5905 §11.2.1 (itself after
/// Marzullo), reduced to what a kind-agnostic selector needs: no per-protocol root distance.

#pragma once

#include <cstdint>
#include <span>

namespace chronos::discipline
{

struct offset_interval
{
    int64_t low{0};
    int64_t high{0};

    [[nodiscard]] constexpr bool contains(int64_t p) const noexcept
    {
        return low <= p && p <= high;
    }
};

struct intersection_result
{
    uint32_t count{0}; ///< Intervals containing @ref point.
    int64_t point{0};  ///< A point of maximal coverage (a low endpoint).
    int64_t low{0};    ///< Intersection of the covering intervals.
    int64_t high{0};
    bool ambiguous{false}; ///< Another disjoint group has the same coverage.

    /// @brief Strict majority of @p total intervals agree.
    [[nodiscard]] constexpr bool majority(uint32_t total) const noexcept
    {
        return !ambiguous && count * 2U > total;
    }
};

/// @brief Find the point of maximal interval coverage. O(n^2), no scratch memory.
[[nodiscard]] intersection_result intersect(std::span<const offset_interval> intervals) noexcept;

} // namespace chronos::discipline
