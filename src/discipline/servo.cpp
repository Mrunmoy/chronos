// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/servo.hpp"

#include "chronos/discipline/detail/wide_math.hpp"

namespace chronos::discipline
{

namespace
{

constexpr int64_t k_ns_per_s = 1'000'000'000;
constexpr int64_t k_ns_per_ms = 1'000'000;
constexpr int64_t k_scale = frequency_offset::k_scale;
// ns-of-offset per ms-of-time expressed in ppb << 16 (1 ns/ms = 1000 ppb).
constexpr uint64_t k_slope_scale = 1000U * static_cast<uint64_t>(k_scale);

} // namespace

// ── construction ────────────────────────────────────────────────

pi_servo::pi_servo(const servo_config& cfg) noexcept
    : m_cfg(cfg)
{
}

errc pi_servo::validate(const servo_config& cfg) noexcept
{
    if (cfg.time_constant_s == 0U || cfg.time_constant_s > k_max_time_constant_s ||
        cfg.max_frequency.scaled_ppb <= 0 || cfg.acquisition_samples < 2U ||
        cfg.acquisition_samples > k_max_acquisition_samples ||
        cfg.acquisition_min_span < std::chrono::milliseconds{1} ||
        cfg.acquisition_min_span.count() > k_max_acquisition_span_ns)
    {
        return errc::invalid_argument;
    }
    return errc::ok;
}

void pi_servo::reset(frequency_offset f, bool known) noexcept
{
    m_freq = detail::clamp_symmetric(f.scaled_ppb, m_cfg.max_frequency.scaled_ppb);
    m_mode = known ? servo_mode::tracking : servo_mode::acquiring;
    m_has_last = false;
    m_count = 0;
}

void pi_servo::notify_step() noexcept
{
    m_has_last = false;
    m_count = 0;
}

// ── estimation ──────────────────────────────────────────────────

int64_t pi_servo::integral_step(int64_t offset_ns, int64_t interval_ns,
                                uint32_t time_constant_s) noexcept
{
    const int64_t tau_ns = int64_t{time_constant_s} * k_ns_per_s;
    if (interval_ns <= tau_ns)
    {
        // offset * mu / (4 tau^2), in ppb << 16: offset_ns * mu_ns * 2^16 / (4e9 * tau_s^2).
        const detail::wide num =
            detail::mul(detail::mul(offset_ns, interval_ns), static_cast<uint64_t>(k_scale));
        const uint64_t den = 4U * static_cast<uint64_t>(k_ns_per_s) *
                             (uint64_t{time_constant_s} * uint64_t{time_constant_s});
        return detail::div_nearest(num, den);
    }
    // offset / (4 mu): offset_ns * 1e9 * 2^16 / (4 * mu_ns). mu is capped so 4 mu fits.
    constexpr int64_t k_max_interval = int64_t{1} << 60;
    const int64_t mu = (interval_ns > k_max_interval) ? k_max_interval : interval_ns;
    const detail::wide num = detail::mul(offset_ns, k_ns_per_s * k_scale);
    return detail::div_nearest(num, 4U * static_cast<uint64_t>(mu));
}

int64_t pi_servo::fit_slope(const int64_t* locals, const int64_t* offsets, uint32_t count) noexcept
{
    // Abscissa in whole ms since the first sample (<= 2^24), ordinate relative to the first
    // offset; slope = (n Sxy - Sx Sy) / (n Sxx - Sx^2) in ns per ms.
    int64_t sx = 0;
    int64_t sxx = 0;
    int64_t sy = 0;
    detail::wide sxy{};
    for (uint32_t i = 0; i < count; ++i)
    {
        const int64_t x = (locals[i] - locals[0]) / k_ns_per_ms;
        const int64_t y = offsets[i] - offsets[0];
        sx += x;
        sxx += x * x;
        sy += y;
        sxy = detail::add(sxy, detail::mul(x, y));
    }
    const auto n = static_cast<int64_t>(count);
    const int64_t den = n * sxx - sx * sx;
    if (den <= 0)
    {
        return 0;
    }
    const detail::wide num =
        detail::sub(detail::mul(sxy, static_cast<uint64_t>(n)), detail::mul(sx, sy));
    return detail::div_nearest(detail::mul(num, k_slope_scale), static_cast<uint64_t>(den));
}

servo_output pi_servo::update(const servo_input& in) noexcept
{
    const int64_t offset = detail::clamp_symmetric(in.offset.count(), k_servo_max_offset_ns);
    if (m_mode == servo_mode::acquiring)
    {
        return acquire(in.local.count(), offset);
    }
    return track(in.local.count(), offset, in.hold_integral);
}

servo_output pi_servo::acquire(int64_t local, int64_t offset) noexcept
{
    if (m_count > 0U && local <= m_locals[m_count - 1U])
    {
        return servo_output{servo_action::ignored, frequency_offset{m_freq}, nanoseconds{0}};
    }
    if (m_count == m_cfg.acquisition_samples)
    {
        // Full: thin rather than slide, so the span keeps growing towards the minimum. Drop
        // the interior sample whose neighbours are closest (first such on ties); with two
        // slots, replace the newest.
        uint32_t drop = m_count - 1U;
        int64_t best_gap = INT64_MAX;
        for (uint32_t i = 1; i + 1U < m_count; ++i)
        {
            const int64_t gap = m_locals[i + 1U] - m_locals[i - 1U];
            if (gap < best_gap)
            {
                best_gap = gap;
                drop = i;
            }
        }
        for (uint32_t i = drop + 1U; i < m_count; ++i)
        {
            m_locals[i - 1U] = m_locals[i];
            m_offsets[i - 1U] = m_offsets[i];
        }
        --m_count;
    }
    m_locals[m_count] = local;
    m_offsets[m_count] = offset;
    ++m_count;
    // Keep the abscissa within the 2^24 ms range of the fit.
    while (m_count > 1U && (local - m_locals[0]) > k_max_acquisition_span_ns)
    {
        for (uint32_t i = 1; i < m_count; ++i)
        {
            m_locals[i - 1U] = m_locals[i];
            m_offsets[i - 1U] = m_offsets[i];
        }
        --m_count;
    }

    if (m_count < m_cfg.acquisition_samples ||
        (local - m_locals[0]) < m_cfg.acquisition_min_span.count())
    {
        return servo_output{servo_action::collected, frequency_offset{m_freq}, nanoseconds{0}};
    }
    const int64_t slope = fit_slope(m_locals.data(), m_offsets.data(), m_count);
    m_freq =
        detail::clamp_symmetric(detail::add_sat(m_freq, slope), m_cfg.max_frequency.scaled_ppb);
    m_mode = servo_mode::tracking;
    m_last_local = local;
    m_has_last = true;
    m_count = 0;
    return servo_output{servo_action::acquired, frequency_offset{m_freq}, nanoseconds{offset}};
}

servo_output pi_servo::track(int64_t local, int64_t offset, bool hold) noexcept
{
    if (m_has_last && local <= m_last_local)
    {
        return servo_output{servo_action::ignored, frequency_offset{m_freq}, nanoseconds{0}};
    }
    if (m_has_last && !hold)
    {
        const int64_t step = integral_step(offset, local - m_last_local, m_cfg.time_constant_s);
        m_freq =
            detail::clamp_symmetric(detail::add_sat(m_freq, step), m_cfg.max_frequency.scaled_ppb);
    }
    m_last_local = local;
    m_has_last = true;
    return servo_output{servo_action::updated, frequency_offset{m_freq}, nanoseconds{offset}};
}

} // namespace chronos::discipline
