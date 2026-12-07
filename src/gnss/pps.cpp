// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/pps.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/u128.hpp"
#include "chronos/core/arithmetic.hpp"

namespace chronos::gnss
{
namespace
{

[[nodiscard]] constexpr int64_t abs64(int64_t v) noexcept
{
    return v < 0 ? -v : v;
}

constexpr int64_t k_max_delay_ns = 1'000'000'000'000; // 1000 s: far beyond any real cable

[[nodiscard]] constexpr uint64_t isqrt(uint64_t v) noexcept
{
    uint64_t r = 0;
    uint64_t bit = uint64_t{1} << 62U;
    while (bit > v)
    {
        bit >>= 2U;
    }
    while (bit != 0U)
    {
        if (v >= r + bit)
        {
            v -= r + bit;
            r = (r >> 1U) + bit;
        }
        else
        {
            r >>= 1U;
        }
        bit >>= 2U;
    }
    return r;
}

} // namespace

result<monotonic_time> capture_time(const tick_correlation& c, uint64_t captured_ticks) noexcept
{
    if (c.hz == 0U || c.mask == 0U)
    {
        return errc::invalid_argument;
    }
    const uint64_t forward = core::counter_delta(captured_ticks, c.ref_ticks, c.mask);
    const bool after = forward <= c.mask / 2U;
    const uint64_t distance = after ? forward : core::counter_delta(c.ref_ticks, captured_ticks, c.mask);
    const result<uint64_t> ns = core::ticks_to_ns(distance, c.hz, rounding::nearest);
    if (!ns.has_value() || ns.value() > uint64_t{INT64_MAX})
    {
        return errc::overflow;
    }
    const auto d = static_cast<int64_t>(ns.value());
    int64_t out = 0;
    const int64_t base = c.ref_time.time_since_epoch().count();
    if (after ? core::add_overflows(base, d, out) : core::sub_overflows(base, d, out))
    {
        return errc::overflow;
    }
    return monotonic_time{nanoseconds{out}};
}

// ── configuration ───────────────────────────────────────────────

errc pps_engine::validate(const pps_config& c, std::size_t window_size) noexcept
{
    const int64_t p = c.period.count();
    if (window_size < 2U || p <= 0 || c.tolerance.count() < 0 || c.tolerance.count() >= p / 4 ||
        c.pulse_width.count() < 0 || c.pulse_width.count() >= p || c.width_tolerance.count() < 0 ||
        c.lock_pulses == 0U || c.reanchor_after == 0U || c.holdover_limit.count() < p ||
        c.delay_compensation.count() > k_max_delay_ns || c.delay_compensation.count() < -k_max_delay_ns ||
        c.max_rate_error_ppm > 100'000U)
    {
        return errc::invalid_argument;
    }
    return errc::ok;
}

pps_engine::pps_engine(const pps_config& config, std::span<pps_window_entry> window) noexcept
    : m_config(config)
    , m_window(window)
    , m_config_status(validate(config, window.size()))
{
}

void pps_engine::reset() noexcept
{
    m_head = 0;
    m_count = 0;
    m_state = pps_state::idle;
    m_last = pps_pulse{};
    m_good_run = 0;
    m_last_has_sequence = false;
    m_edges_since_accept = 0;
    m_alt_run = 0;
    m_stats = pps_statistics{};
}

// ── window ──────────────────────────────────────────────────────

void pps_engine::push_window(monotonic_time t, uint64_t index, int64_t error,
                             bool has_error) noexcept
{
    const std::size_t cap = m_window.size();
    const std::size_t slot = (m_head + m_count) % cap;
    m_window[slot] = pps_window_entry{t, index, error, has_error};
    if (m_count < cap)
    {
        ++m_count;
    }
    else
    {
        m_head = (m_head + 1U) % cap;
    }
}

const pps_window_entry& pps_engine::oldest() const noexcept
{
    return m_window[m_head];
}

const pps_window_entry& pps_engine::newest() const noexcept
{
    return m_window[(m_head + m_count - 1U) % m_window.size()];
}

result<frequency_offset> pps_engine::frequency() const noexcept
{
    if (m_count < 2U)
    {
        return errc::unavailable;
    }
    const pps_window_entry& a = oldest();
    const pps_window_entry& b = newest();
    const uint64_t periods = b.index - a.index;
    const int64_t local_span = (b.on_time - a.on_time).count();
    uint64_t nominal = 0;
    bool ovf = false;
    uint64_t rem = 0;
    nominal = core::mul_div(periods, static_cast<uint64_t>(m_config.period.count()), 1U, rem, ovf);
    if (ovf || nominal > uint64_t{INT64_MAX} || nominal == 0U)
    {
        return errc::overflow;
    }
    const int64_t dev = local_span - static_cast<int64_t>(nominal);
    // dev / nominal in ppb << 16.
    const uint64_t mag = core::mul_div(static_cast<uint64_t>(abs64(dev)),
                                       core::k_ns_per_s * uint64_t{frequency_offset::k_scale},
                                       nominal, rem, ovf);
    if (ovf || mag > uint64_t{INT64_MAX})
    {
        return errc::overflow;
    }
    const auto v = static_cast<int64_t>(mag);
    return frequency_offset{dev < 0 ? -v : v};
}

nanoseconds pps_engine::estimated_period() const noexcept
{
    if (m_count < 2U)
    {
        return m_config.period;
    }
    const pps_window_entry& a = oldest();
    const pps_window_entry& b = newest();
    const auto periods = static_cast<int64_t>(b.index - a.index);
    if (periods <= 0)
    {
        return m_config.period;
    }
    return nanoseconds{core::div_round((b.on_time - a.on_time).count(), periods,
                                       rounding::nearest)};
}

pps_statistics pps_engine::statistics() const noexcept
{
    pps_statistics s = m_stats;
    int64_t sum = 0;
    int64_t max_abs = 0;
    core::u128 sq{};
    uint32_t n = 0;
    for (std::size_t i = 0; i < m_count; ++i)
    {
        const pps_window_entry& e = m_window[(m_head + i) % m_window.size()];
        if (!e.has_error)
        {
            continue;
        }
        const int64_t a = abs64(e.error_ns);
        sum += e.error_ns;
        max_abs = a > max_abs ? a : max_abs;
        sq = core::add(sq, core::mul_64x64(static_cast<uint64_t>(a), static_cast<uint64_t>(a)));
        ++n;
    }
    s.jitter_samples = n;
    if (n > 0U)
    {
        uint64_t rem = 0;
        const core::u128 mean_sq = core::div_128_64(sq, n, rem);
        s.jitter_mean = nanoseconds{sum / static_cast<int64_t>(n)};
        s.jitter_rms = nanoseconds{static_cast<int64_t>(isqrt(mean_sq.lo))};
        s.jitter_max = nanoseconds{max_abs};
    }
    return s;
}

// ── edge processing ─────────────────────────────────────────────

bool pps_engine::is_on_time_edge(signal_edge e) const noexcept
{
    if (e == signal_edge::unspecified)
    {
        return true;
    }
    return (m_config.polarity == pulse_polarity::active_high) ? e == signal_edge::rising
                                                               : e == signal_edge::falling;
}

monotonic_time pps_engine::on_time_of(const pps_capture& c) const noexcept
{
    return core::saturating_add(c.time, -m_config.delay_compensation);
}

nanoseconds pps_engine::gap_allowance(uint64_t periods) const noexcept
{
    // Tolerance plus worst-case accumulated rate error over the extra periods.
    const uint64_t extra = periods > 0U ? periods - 1U : 0U;
    uint64_t rem = 0;
    bool ovf = false;
    const uint64_t span =
        core::mul_div(extra, static_cast<uint64_t>(m_config.period.count()), 1U, rem, ovf);
    bool ovf2 = false;
    const uint64_t drift = core::mul_div(span, m_config.max_rate_error_ppm, 1'000'000U, rem, ovf2);
    if (ovf || ovf2 || drift > uint64_t{INT64_MAX / 2})
    {
        return nanoseconds::max();
    }
    return m_config.tolerance + nanoseconds{static_cast<int64_t>(drift)};
}

pps_result pps_engine::anchor(monotonic_time t, const pps_capture& c) noexcept
{
    ++m_generation;
    ++m_stats.anchors;
    m_head = 0;
    m_count = 0;
    push_window(t, 0U, 0, false);
    m_last = pps_pulse{t, 0U, m_generation, 0U, nanoseconds{0}};
    m_state = pps_state::acquiring;
    m_good_run = 1;
    m_alt_run = 0;
    m_edges_since_accept = 0;
    m_last_has_sequence = c.has_sequence;
    m_last_sequence = c.sequence;
    if (m_config.lock_pulses <= 1U)
    {
        m_state = pps_state::locked;
    }
    return pps_result{pulse_verdict::anchored, m_last};
}

pps_result pps_engine::on_edge(const pps_capture& c) noexcept
{
    if (m_config_status != errc::ok)
    {
        ++m_stats.spurious;
        return pps_result{pulse_verdict::spurious, {}};
    }
    const monotonic_time t = on_time_of(c);

    if (!is_on_time_edge(c.edge))
    {
        ++m_stats.trailing_edges;
        if (m_state != pps_state::idle && m_config.pulse_width.count() > 0)
        {
            const nanoseconds width = core::saturating_diff(t, m_last.on_time);
            if (abs64((width - m_config.pulse_width).count()) > m_config.width_tolerance.count())
            {
                ++m_stats.width_violations;
            }
        }
        return pps_result{pulse_verdict::trailing_edge, {}};
    }

    if (m_state == pps_state::idle || m_state == pps_state::lost)
    {
        return anchor(t, c);
    }

    const int64_t dt = core::saturating_diff(t, m_last.on_time).count();
    const int64_t tol = m_config.tolerance.count();
    const bool same_sequence = c.has_sequence && m_last_has_sequence &&
                               c.sequence == m_last_sequence;
    if (same_sequence || (dt >= -tol && dt <= tol))
    {
        ++m_stats.duplicates;
        return pps_result{pulse_verdict::duplicate, {}};
    }
    if (dt < 0)
    {
        ++m_stats.out_of_order;
        return pps_result{pulse_verdict::out_of_order, {}};
    }
    if (c.edge == signal_edge::unspecified && m_config.pulse_width.count() > 0 &&
        abs64(dt - m_config.pulse_width.count()) <= m_config.width_tolerance.count())
    {
        ++m_stats.trailing_edges;
        return pps_result{pulse_verdict::trailing_edge, {}};
    }

    ++m_edges_since_accept;
    const bool had_estimate = m_count >= 2U;
    const int64_t period = estimated_period().count();
    const int64_t n = core::div_round(dt, period, rounding::nearest);
    if (dt > m_config.holdover_limit.count())
    {
        m_stats.missing += static_cast<uint32_t>((n - 1) > INT32_MAX ? INT32_MAX : n - 1);
        return anchor(t, c);
    }
    const nanoseconds allowance = gap_allowance(static_cast<uint64_t>(n > 0 ? n : 0));
    if (n >= 1 && allowance.count() >= m_config.period.count() / 2)
    {
        // Gap too long to number pulses unambiguously: start a new generation.
        m_stats.missing += static_cast<uint32_t>(n - 1);
        return anchor(t, c);
    }
    const int64_t residual = dt - n * period;
    if (n < 1 || abs64(residual) > allowance.count())
    {
        ++m_stats.spurious;
        if (m_alt_run > 0U)
        {
            const int64_t adt = core::saturating_diff(t, m_alt_last).count();
            const int64_t an = core::div_round(adt, m_config.period.count(), rounding::nearest);
            const bool consistent =
                an >= 1 && adt <= m_config.holdover_limit.count() &&
                abs64(adt - an * m_config.period.count()) <= gap_allowance(
                                                                     static_cast<uint64_t>(an))
                                                                     .count();
            m_alt_run = consistent ? m_alt_run + 1U : 1U;
        }
        else
        {
            m_alt_run = 1U;
        }
        m_alt_last = t;
        if (m_alt_run >= m_config.reanchor_after)
        {
            return anchor(t, c);
        }
        return pps_result{pulse_verdict::spurious, {}};
    }

    if (c.has_sequence && m_last_has_sequence &&
        c.sequence - m_last_sequence != m_edges_since_accept)
    {
        ++m_stats.sequence_gaps;
    }
    const auto missed = static_cast<uint32_t>(n - 1);
    m_stats.missing += missed;
    ++m_stats.accepted;
    m_last = pps_pulse{t, m_last.index + static_cast<uint64_t>(n), m_generation, missed,
                       nanoseconds{residual}};
    // Interval errors count as jitter only once a measured period exists; before that they
    // also contain the (unknown) rate offset.
    push_window(t, m_last.index, residual, had_estimate);
    m_last_has_sequence = c.has_sequence;
    m_last_sequence = c.sequence;
    m_edges_since_accept = 0;
    m_alt_run = 0;

    if (m_state == pps_state::holdover || missed > m_config.max_missing)
    {
        m_state = pps_state::acquiring;
        m_good_run = 1;
    }
    else
    {
        ++m_good_run;
    }
    if (m_good_run >= m_config.lock_pulses)
    {
        m_state = pps_state::locked;
    }
    return pps_result{pulse_verdict::accepted, m_last};
}

pps_state pps_engine::service(monotonic_time now) noexcept
{
    if (m_state == pps_state::idle || m_state == pps_state::lost)
    {
        return m_state;
    }
    const nanoseconds gap = core::saturating_diff(now, m_last.on_time);
    const nanoseconds missing_bound =
        m_config.period * static_cast<int64_t>(m_config.max_missing + 1U) + m_config.tolerance;
    if (gap > m_config.holdover_limit)
    {
        m_state = pps_state::lost;
    }
    else if (m_state == pps_state::locked && gap > missing_bound)
    {
        m_state = pps_state::holdover;
    }
    return m_state;
}

} // namespace chronos::gnss
