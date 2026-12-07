// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file outlier_filter.hpp
/// @brief Per-reference median/MAD (Hampel) outlier gate over a bounded window.
///
/// A sample is an outlier when |x - median| > max(k * MAD, floor) over the previous window
/// values. Every sample, accepted or not, enters the window, so a genuine, persistent change
/// of the reference moves the median and is accepted after about half a window of samples,
/// while an isolated spike is rejected. Integer only.

#pragma once

#include <array>
#include <cstdint>

namespace chronos::discipline
{

class outlier_filter
{
public:
    static constexpr uint32_t k_window = 8U;      ///< Window length (samples).
    static constexpr uint32_t k_min_samples = 3U; ///< Below this every sample passes.

    struct verdict
    {
        bool outlier{false};
        int64_t median{0};
        int64_t threshold{0};
    };

    /// @brief Judge @p value against the current window, then insert it.
    /// @param floor_ns Minimum gate half-width (e.g. derived from the sample's own error bound).
    /// @param mad_multiplier k (>= 1).
    [[nodiscard]] verdict judge_and_insert(int64_t value, int64_t floor_ns,
                                           uint32_t mad_multiplier) noexcept;

    void clear() noexcept
    {
        m_count = 0;
        m_next = 0;
    }
    [[nodiscard]] uint32_t size() const noexcept
    {
        return m_count;
    }

    /// @brief Median of @p n values (n >= 1; values are reordered). Even n: lower-middle
    ///        and upper-middle averaged, rounding toward negative infinity.
    [[nodiscard]] static int64_t median_of(int64_t* values, uint32_t n) noexcept;

private:
    std::array<int64_t, k_window> m_values{};
    uint32_t m_count{0};
    uint32_t m_next{0};
};

} // namespace chronos::discipline
