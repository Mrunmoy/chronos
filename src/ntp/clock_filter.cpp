// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/clock_filter.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/ntp/on_wire.hpp"

namespace chronos::ntp
{
namespace
{

nanoseconds cap(nanoseconds v) noexcept
{
    return (v > k_max_dispersion) ? k_max_dispersion : v;
}

nanoseconds magnitude(nanoseconds v) noexcept
{
    if (v == nanoseconds::min())
    {
        return nanoseconds::max();
    }
    return (v.count() < 0) ? -v : v;
}

} // namespace

void clock_filter::reset() noexcept
{
    for (tuple& t : m_stages)
    {
        t = tuple{nanoseconds{0}, k_max_dispersion, k_max_dispersion, monotonic_time{}, false};
    }
    m_out = filter_output{};
}

void clock_filter::shift_in(const tuple& tup) noexcept
{
    for (size_t i = k_filter_stages - 1U; i > 0U; --i)
    {
        m_stages[i] = m_stages[i - 1U];
    }
    m_stages[0] = tup;
}

void clock_filter::add_dummy(monotonic_time t) noexcept
{
    shift_in(tuple{nanoseconds{0}, k_max_dispersion, k_max_dispersion, t, false});
}

bool clock_filter::add(nanoseconds offset, nanoseconds delay, nanoseconds dispersion,
                       monotonic_time t, nanoseconds precision, nanoseconds poll_interval,
                       bool system_synchronised) noexcept
{
    shift_in(tuple{offset, delay, cap(dispersion), t, true});

    // Sort stage indices by increasing delay (stable insertion sort over 8 entries).
    std::array<size_t, k_filter_stages> order{};
    for (size_t i = 0; i < k_filter_stages; ++i)
    {
        order[i] = i;
    }
    for (size_t i = 1; i < k_filter_stages; ++i)
    {
        const size_t key = order[i];
        size_t j = i;
        while (j > 0U && m_stages[order[j - 1U]].delay > m_stages[key].delay)
        {
            order[j] = order[j - 1U];
            --j;
        }
        order[j] = key;
    }

    const tuple& best = m_stages[order[0]];
    if (!best.real)
    {
        return false;
    }

    // Peer dispersion: each stage aged to the newest sample, weighted 2^-(i+1).
    nanoseconds disp{0};
    size_t n = 0;
    detail::square_sum sq;
    for (size_t i = 0; i < k_filter_stages; ++i)
    {
        const tuple& s = m_stages[order[i]];
        const nanoseconds aged = s.real ? cap(core::saturating_add(s.dispersion, phi_growth(t - s.t)))
                                        : k_max_dispersion;
        disp += nanoseconds{aged.count() >> (i + 1U)};
        if (s.real)
        {
            if (n > 0U)
            {
                const nanoseconds d = core::saturating_add(best.offset, -s.offset);
                sq.add(magnitude(d) > k_max_dispersion ? k_max_dispersion.count() : d.count());
            }
            ++n;
        }
    }
    nanoseconds jitter = (n > 1U) ? sq.rms(n - 1U) : nanoseconds{0};
    if (jitter < precision)
    {
        jitter = precision;
    }

    if (m_out.valid)
    {
        // Prime directive: never reuse a sample or use one older than the last published.
        if (best.t <= m_out.t && system_synchronised)
        {
            return false;
        }
        // Popcorn spike suppressor.
        const nanoseconds jump = magnitude(core::saturating_add(best.offset, -m_out.offset));
        const nanoseconds gate{(jitter.count() > INT64_MAX / k_spike_gate)
                                   ? INT64_MAX
                                   : jitter.count() * k_spike_gate};
        if (jump > gate && (best.t - m_out.t) < poll_interval * 2)
        {
            return false;
        }
    }

    m_out.offset = best.offset;
    m_out.delay = best.delay;
    m_out.dispersion = disp;
    m_out.jitter = jitter;
    m_out.t = best.t;
    m_out.valid = true;
    return true;
}

nanoseconds clock_filter::dispersion_at(monotonic_time now) const noexcept
{
    if (!m_out.valid)
    {
        return k_max_dispersion;
    }
    return cap(core::saturating_add(m_out.dispersion, phi_growth(now - m_out.t)));
}

} // namespace chronos::ntp
