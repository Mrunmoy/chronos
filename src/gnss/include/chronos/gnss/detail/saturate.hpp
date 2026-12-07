// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file saturate.hpp
/// @brief Saturating time-point arithmetic for untrusted timestamps (private to gnss).

#pragma once

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::gnss::detail
{

/// @brief a - b, saturated to the nanoseconds range.
template <typename Domain>
[[nodiscard]] constexpr nanoseconds sat_diff(time_point<Domain> a, time_point<Domain> b) noexcept
{
    int64_t d = 0;
    if (core::sub_overflows(a.time_since_epoch().count(), b.time_since_epoch().count(), d))
    {
        return (a > b) ? nanoseconds::max() : nanoseconds::min();
    }
    return nanoseconds{d};
}

/// @brief t + d, saturated to the representable range.
template <typename Domain>
[[nodiscard]] constexpr time_point<Domain> sat_add(time_point<Domain> t, nanoseconds d) noexcept
{
    return time_point<Domain>{core::saturating_add(t.time_since_epoch(), d)};
}

} // namespace chronos::gnss::detail
