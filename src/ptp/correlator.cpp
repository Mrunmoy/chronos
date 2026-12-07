// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/correlator.hpp"

#include "chronos/ptp/delay.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/u128.hpp"

namespace chronos::ptp
{
namespace
{

constexpr uint64_t k_scaled_ppb_per_unit = 1'000'000'000ULL * 65536ULL;

[[nodiscard]] int64_t mid(const cross_timestamp& s) noexcept
{
    const int64_t b = s.before.time_since_epoch().count();
    const int64_t a = s.after.time_since_epoch().count();
    return b + (a - b) / 2;
}

[[nodiscard]] int64_t half_width(const cross_timestamp& s) noexcept
{
    const int64_t w = s.after.time_since_epoch().count() - s.before.time_since_epoch().count();
    return w / 2 + (w % 2);
}

[[nodiscard]] uint64_t magnitude(int64_t v) noexcept
{
    return v < 0 ? (~static_cast<uint64_t>(v) + 1U) : static_cast<uint64_t>(v);
}

} // namespace

errc linear_correlator::add_sample(const cross_timestamp& s) noexcept
{
    if (s.after < s.before)
    {
        return errc::invalid_argument;
    }
    if (m_count == 0 || s.hw <= m_last.hw || s.before <= m_last.before)
    {
        const bool restarted = m_count != 0;
        m_last = s;
        m_count = 1;
        m_rate = {};
        m_rate_error_ppb = 0;
        return restarted ? errc::stale : errc::ok;
    }
    const int64_t dh = s.hw.count() - m_last.hw.count();
    const int64_t dm = mid(s) - mid(m_last);
    int64_t diff = 0;
    if (core::sub_overflows(dm, dh, diff))
    {
        return errc::invalid_argument;
    }
    uint64_t rem = 0;
    bool overflowed = false;
    const uint64_t q = core::mul_div(magnitude(diff), k_scaled_ppb_per_unit,
                                     static_cast<uint64_t>(dh), rem, overflowed);
    if (overflowed || q > static_cast<uint64_t>(INT64_MAX))
    {
        return errc::invalid_argument;
    }
    const uint64_t widths = magnitude(half_width(s)) + magnitude(half_width(m_last));
    const uint64_t err = core::mul_div(widths, 1'000'000'000ULL, static_cast<uint64_t>(dh), rem,
                                       overflowed);
    m_prev = m_last;
    m_last = s;
    m_count = 2;
    m_rate = frequency_offset{diff < 0 ? -static_cast<int64_t>(q) : static_cast<int64_t>(q)};
    m_rate_error_ppb = overflowed ? UINT32_MAX : err + (rem != 0U ? 1U : 0U);
    return errc::ok;
}

result<chronos::timestamp<monotonic_domain>> linear_correlator::to_monotonic(uint8_t hw_clock,
                                                                             nanoseconds hw_time) const noexcept
{
    if (hw_clock != m_cfg.hw_clock || m_count == 0)
    {
        return errc::unavailable;
    }
    int64_t delta = 0;
    if (core::sub_overflows(hw_time.count(), m_last.hw.count(), delta) ||
        magnitude(delta) > magnitude(m_cfg.max_extrapolation.count()))
    {
        return errc::stale;
    }
    uint64_t rem = 0;
    bool overflowed = false;
    const uint64_t adj = core::mul_div(magnitude(delta), magnitude(m_rate.scaled_ppb),
                                       k_scaled_ppb_per_unit, rem, overflowed);
    if (overflowed || adj > static_cast<uint64_t>(INT64_MAX))
    {
        return errc::overflow;
    }
    const bool negative = (delta < 0) != (m_rate.scaled_ppb < 0);
    const int64_t signed_adj = negative ? -static_cast<int64_t>(adj) : static_cast<int64_t>(adj);
    int64_t mono = 0;
    if (core::add_overflows(mid(m_last), delta, mono) || core::add_overflows(mono, signed_adj, mono))
    {
        return errc::overflow;
    }
    const uint64_t ppb = uint64_t{m_cfg.rate_tolerance_ppb} + m_rate_error_ppb;
    const nanoseconds drift =
        scale_by_ppb(nanoseconds{delta}, ppb > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(ppb));
    nanoseconds unc = core::saturating_add(nanoseconds{half_width(m_last)}, m_cfg.sample_uncertainty);
    unc = core::saturating_add(unc, drift);
    return chronos::timestamp<monotonic_domain>{monotonic_time{nanoseconds{mono}}, unc};
}

} // namespace chronos::ptp
