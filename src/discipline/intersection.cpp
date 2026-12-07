// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/intersection.hpp"

namespace chronos::discipline
{

intersection_result intersect(std::span<const offset_interval> intervals) noexcept
{
    intersection_result best{};
    // The deepest overlap always starts at some interval's low endpoint.
    for (const offset_interval& candidate : intervals)
    {
        const int64_t p = candidate.low;
        uint32_t count = 0;
        int64_t low = INT64_MIN;
        int64_t high = INT64_MAX;
        for (const offset_interval& iv : intervals)
        {
            if (iv.contains(p))
            {
                ++count;
                low = (iv.low > low) ? iv.low : low;
                high = (iv.high < high) ? iv.high : high;
            }
        }
        if (count > best.count)
        {
            best = intersection_result{count, p, low, high, false};
        }
        else if (count == best.count && count > 0U && (low > best.high || high < best.low))
        {
            best.ambiguous = true;
        }
    }
    return best;
}

} // namespace chronos::discipline
