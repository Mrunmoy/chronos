// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file clock_filter.hpp
/// @brief Per-association clock filter (RFC 5905 §10, A.5.2) in integer nanoseconds.
///
/// Eight-stage register of (offset, delay, dispersion, time) tuples, initialised to the dummy
/// tuple (0, MAXDISP, MAXDISP). For each update the stages are sorted by delay; the best tuple
/// supplies offset and delay, the peer dispersion is sum(epsilon_i / 2^(i+1)) over all stages
/// with each epsilon aged by PHI since its sample, and the jitter is the RMS of the offset
/// differences to the best tuple over the n valid stages, divided by n - 1 inside the root
/// (erratum 5600), floored at the local precision. A new value is published only if the best
/// tuple is newer than the last one used ("prime directive", A.5.2) unless the system has never
/// been synchronised, and the popcorn spike suppressor (SGATE = 3) rejects an offset jump
/// larger than 3 * jitter arriving within two poll intervals of the last one.
///
/// Offsets here are "reference minus local monotonic" (see on_wire.hpp).

#pragma once

#include "chronos/core/time.hpp"
#include "chronos/core/u128.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace chronos::ntp
{

inline constexpr size_t k_filter_stages = 8; ///< NSTAGE.
inline constexpr int64_t k_spike_gate = 3;   ///< SGATE (A.5.2).

namespace detail
{

/// @brief floor(sqrt(v)) for a 128-bit value (result fits 64 bits).
[[nodiscard]] constexpr uint64_t isqrt(core::u128 v) noexcept
{
    uint64_t lo = 0;
    uint64_t hi = UINT64_MAX;
    // Invariant: lo^2 <= v, (hi + 1)^2 > v. 64 iterations at most.
    while (lo < hi)
    {
        const uint64_t mid = lo + ((hi - lo) >> 1U) + 1U;
        const core::u128 sq = core::mul_64x64(mid, mid);
        if (core::less(v, sq))
        {
            hi = mid - 1U;
        }
        else
        {
            lo = mid;
        }
    }
    return lo;
}

/// @brief Accumulates squared nanosecond deviations without overflow.
struct square_sum
{
    core::u128 sum{};

    constexpr void add(int64_t deviation) noexcept
    {
        const uint64_t m = (deviation < 0) ? (~static_cast<uint64_t>(deviation) + 1U)
                                           : static_cast<uint64_t>(deviation);
        sum = core::add(sum, core::mul_64x64(m, m));
    }

    /// @brief sqrt(sum / divisor), saturating at INT64_MAX ns.
    [[nodiscard]] constexpr nanoseconds rms(uint64_t divisor) const noexcept
    {
        if (divisor == 0U)
        {
            return nanoseconds{0};
        }
        uint64_t rem = 0;
        const core::u128 q = core::div_128_64(sum, divisor, rem);
        const uint64_t r = isqrt(q);
        return nanoseconds{r > static_cast<uint64_t>(INT64_MAX) ? INT64_MAX
                                                                : static_cast<int64_t>(r)};
    }
};

} // namespace detail

/// @brief Peer statistics produced by the filter (RFC 5905 Figure 19).
struct filter_output
{
    nanoseconds offset{0};     ///< theta (reference - local monotonic).
    nanoseconds delay{0};      ///< delta.
    nanoseconds dispersion{0}; ///< epsilon at time @ref t.
    nanoseconds jitter{0};     ///< psi.
    monotonic_time t{};        ///< Local time of the selected sample.
    bool valid{false};         ///< At least one real sample has been published.
};

class clock_filter
{
public:
    clock_filter() noexcept
    {
        reset();
    }

    /// @brief Return to the initial condition (all dummy tuples, nothing published).
    void reset() noexcept;

    /// @brief Shift in a real sample taken at local time @p t.
    /// @param precision Local precision (lower bound of jitter), positive nanoseconds.
    /// @param poll_interval Current poll interval (spike-gate window is twice this).
    /// @param system_synchronised Whether the system has been synchronised (prime directive).
    /// @return true when a new filter output was published.
    bool add(nanoseconds offset, nanoseconds delay, nanoseconds dispersion, monotonic_time t,
             nanoseconds precision, nanoseconds poll_interval, bool system_synchronised) noexcept;

    /// @brief Shift in the dummy tuple (called when three polls went unanswered, §10).
    void add_dummy(monotonic_time t) noexcept;

    [[nodiscard]] const filter_output& output() const noexcept
    {
        return m_out;
    }

    /// @brief Peer dispersion aged to @p now (epsilon + PHI * (now - t)), capped at MAXDISP.
    [[nodiscard]] nanoseconds dispersion_at(monotonic_time now) const noexcept;

private:
    struct tuple
    {
        nanoseconds offset{0};
        nanoseconds delay{0};
        nanoseconds dispersion{0};
        monotonic_time t{};
        bool real{false};
    };

    void shift_in(const tuple& tup) noexcept;

    std::array<tuple, k_filter_stages> m_stages{}; ///< [0] newest.
    filter_output m_out{};
};

} // namespace chronos::ntp
