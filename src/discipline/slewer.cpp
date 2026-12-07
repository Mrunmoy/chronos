// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/slewer.hpp"

#include "chronos/discipline/detail/wide_math.hpp"

namespace chronos::discipline
{

namespace
{

constexpr uint64_t k_ns_per_s = 1'000'000'000U;
constexpr int64_t k_scale = frequency_offset::k_scale;

// Phase (ns << 16) removed by running @p rate (ppb << 16) for @p dt_ns.
[[nodiscard]] int64_t removed(int64_t rate, int64_t dt_ns) noexcept
{
    return detail::mul_div_nearest(rate, dt_ns, k_ns_per_s);
}

[[nodiscard]] int64_t to_ns(int64_t sub) noexcept
{
    return detail::div_nearest(detail::make_wide(sub), static_cast<uint64_t>(k_scale));
}

[[nodiscard]] int sign(int64_t v) noexcept
{
    return (v > 0) ? 1 : ((v < 0) ? -1 : 0);
}

} // namespace

void slewer::reset(nanoseconds now, frequency_offset base) noexcept
{
    m_base = base.scaled_ppb;
    m_requested = 0;
    m_rate = 0;
    m_start = now.count();
    m_pending = 0;
    m_applied = 0;
    m_stop = INT64_MAX;
    m_prev_start = m_start;
    m_prev_applied = 0;
    m_prev_rate = 0;
    m_saturated = false;
}

int64_t slewer::pending_sub_at(int64_t t) const noexcept
{
    return m_pending - removed(m_rate, t - m_start);
}

int64_t slewer::applied_sub_at(int64_t t) const noexcept
{
    if (t >= m_start)
    {
        return m_applied + removed(m_rate, t - m_start);
    }
    return m_prev_applied + removed(m_prev_rate, t - m_prev_start);
}

nanoseconds slewer::pending_at(nanoseconds t) const noexcept
{
    return nanoseconds{to_ns(pending_sub_at(t.count()))};
}

nanoseconds slewer::applied_at(nanoseconds t) const noexcept
{
    return nanoseconds{to_ns(applied_sub_at(t.count()))};
}

void slewer::apply_limits() noexcept
{
    const int64_t limit = m_cfg.clock_max.scaled_ppb;
    const int64_t total = detail::clamp_symmetric(m_base + m_requested, limit);
    const int64_t eff = total - m_base;
    if (eff != m_requested)
    {
        m_saturated = true;
    }
    m_rate = eff;
    if (eff == 0)
    {
        m_stop = INT64_MAX;
        return;
    }
    if (sign(m_pending) != sign(eff))
    {
        m_stop = m_start;
        return;
    }
    // ceil(|pending| * 1e9 / |rate|): the instant the pending phase is used up.
    const detail::wide num =
        detail::mul(detail::abs_sat(m_pending), static_cast<int64_t>(k_ns_per_s));
    uint64_t rem = 0;
    core::u128 q = core::div_128_64(num.magnitude, detail::magnitude_of(eff), rem);
    if (rem != 0U)
    {
        q = core::add(q, uint64_t{1});
    }
    if (q.hi != 0U || q.lo > static_cast<uint64_t>(INT64_MAX - m_start))
    {
        m_stop = INT64_MAX;
        return;
    }
    m_stop = m_start + static_cast<int64_t>(q.lo);
}

void slewer::begin_segment(int64_t now, int64_t pending_sub) noexcept
{
    const int64_t applied = applied_sub_at(now);
    if (now != m_start)
    {
        m_prev_start = m_start;
        m_prev_applied = m_applied;
        m_prev_rate = m_rate;
    }
    m_start = now;
    m_pending = pending_sub;
    m_applied = applied;
    apply_limits();
}

void slewer::set_base(nanoseconds now, frequency_offset base) noexcept
{
    if (base.scaled_ppb == m_base)
    {
        return;
    }
    const int64_t pending = pending_sub_at(now.count());
    m_base = base.scaled_ppb;
    begin_segment(now.count(), pending);
}

void slewer::set_pending(nanoseconds now, nanoseconds phase, bool at_max_rate) noexcept
{
    const int64_t p = detail::clamp_symmetric(phase.count(), k_max_pending_ns) * k_scale;
    const int64_t max_slew = m_cfg.max_slew.scaled_ppb;
    if (at_max_rate)
    {
        m_requested = sign(p) * max_slew;
    }
    else
    {
        // phase / tau in ppb << 16 is (ns << 16) / tau_s.
        const int64_t want = detail::div_nearest(detail::make_wide(p), m_cfg.time_constant_s);
        m_requested = detail::clamp_symmetric(want, max_slew);
        if (m_requested != want)
        {
            m_saturated = true;
        }
    }
    begin_segment(now.count(), p);
}

void slewer::settle(nanoseconds now) noexcept
{
    if (m_rate != 0 && now.count() >= m_stop)
    {
        m_requested = 0;
        begin_segment(now.count(), pending_sub_at(now.count()));
    }
}

bool slewer::take_saturated() noexcept
{
    const bool s = m_saturated;
    m_saturated = false;
    return s;
}

} // namespace chronos::discipline
