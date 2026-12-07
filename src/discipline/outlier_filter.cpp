// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/outlier_filter.hpp"

#include "chronos/discipline/detail/wide_math.hpp"

namespace chronos::discipline
{

int64_t outlier_filter::median_of(int64_t* values, uint32_t n) noexcept
{
    for (uint32_t i = 1; i < n; ++i)
    {
        const int64_t v = values[i];
        uint32_t j = i;
        while (j > 0U && values[j - 1U] > v)
        {
            values[j] = values[j - 1U];
            --j;
        }
        values[j] = v;
    }
    if ((n & 1U) != 0U)
    {
        return values[n / 2U];
    }
    const int64_t lo = values[(n / 2U) - 1U];
    const int64_t hi = values[n / 2U];
    // Overflow-free floor((lo + hi) / 2).
    return (lo / 2) + (hi / 2) + (((lo % 2) + (hi % 2)) >> 1);
}

outlier_filter::verdict outlier_filter::judge_and_insert(int64_t value, int64_t floor_ns,
                                                         uint32_t mad_multiplier) noexcept
{
    verdict v{};
    if (m_count >= k_min_samples)
    {
        std::array<int64_t, k_window> scratch{};
        for (uint32_t i = 0; i < m_count; ++i)
        {
            scratch[i] = m_values[i];
        }
        v.median = median_of(scratch.data(), m_count);
        for (uint32_t i = 0; i < m_count; ++i)
        {
            scratch[i] = detail::abs_sat(detail::add_sat(m_values[i], -v.median));
        }
        const int64_t mad = median_of(scratch.data(), m_count);
        const int64_t gate = detail::mul_div_nearest(mad, int64_t{mad_multiplier}, 1U);
        v.threshold = (gate > floor_ns) ? gate : floor_ns;
        v.outlier = detail::abs_sat(detail::add_sat(value, -v.median)) > v.threshold;
    }
    m_values[m_next] = value;
    m_next = (m_next + 1U) % k_window;
    if (m_count < k_window)
    {
        ++m_count;
    }
    return v;
}

} // namespace chronos::discipline
