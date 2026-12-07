// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/servo_float.hpp"

#include <cmath>

namespace chronos::discipline
{

namespace
{

constexpr double k_scale = static_cast<double>(frequency_offset::k_scale);

double clamp(double v, double lim) noexcept
{
    return (v > lim) ? lim : ((v < -lim) ? -lim : v);
}

} // namespace

void float_pi_servo::reset(frequency_offset f, bool known) noexcept
{
    const double lim = static_cast<double>(m_cfg.max_frequency.scaled_ppb) / k_scale;
    m_freq_ppb = clamp(static_cast<double>(f.scaled_ppb) / k_scale, lim);
    m_mode = known ? servo_mode::tracking : servo_mode::acquiring;
    m_has_last = false;
    m_count = 0;
}

void float_pi_servo::notify_step() noexcept
{
    m_has_last = false;
    m_count = 0;
}

frequency_offset float_pi_servo::frequency() const noexcept
{
    return frequency_offset{static_cast<int64_t>(std::llround(m_freq_ppb * k_scale))};
}

servo_output float_pi_servo::update(const servo_input& in) noexcept
{
    const double lim = static_cast<double>(m_cfg.max_frequency.scaled_ppb) / k_scale;
    const int64_t local = in.local.count();
    int64_t offset = in.offset.count();
    offset = (offset > k_servo_max_offset_ns)
                 ? k_servo_max_offset_ns
                 : ((offset < -k_servo_max_offset_ns) ? -k_servo_max_offset_ns : offset);
    if (m_mode == servo_mode::acquiring)
    {
        if (m_count > 0U && local <= m_locals[m_count - 1U])
        {
            return servo_output{servo_action::ignored, frequency(), nanoseconds{0}};
        }
        if (m_count == m_cfg.acquisition_samples)
        {
            uint32_t drop = m_count - 1U;
            int64_t best = INT64_MAX;
            for (uint32_t i = 1; i + 1U < m_count; ++i)
            {
                const int64_t gap = m_locals[i + 1U] - m_locals[i - 1U];
                if (gap < best)
                {
                    best = gap;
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
        if (m_count < m_cfg.acquisition_samples ||
            (local - m_locals[0]) < m_cfg.acquisition_min_span.count())
        {
            return servo_output{servo_action::collected, frequency(), nanoseconds{0}};
        }
        const double n = static_cast<double>(m_count);
        double mx = 0.0;
        double my = 0.0;
        for (uint32_t i = 0; i < m_count; ++i)
        {
            mx += static_cast<double>(m_locals[i] - m_locals[0]);
            my += static_cast<double>(m_offsets[i] - m_offsets[0]);
        }
        mx /= n;
        my /= n;
        double sxy = 0.0;
        double sxx = 0.0;
        for (uint32_t i = 0; i < m_count; ++i)
        {
            const double dx = static_cast<double>(m_locals[i] - m_locals[0]) - mx;
            sxy += dx * (static_cast<double>(m_offsets[i] - m_offsets[0]) - my);
            sxx += dx * dx;
        }
        if (sxx > 0.0)
        {
            m_freq_ppb = clamp(m_freq_ppb + 1e9 * sxy / sxx, lim);
        }
        m_mode = servo_mode::tracking;
        m_last_local = local;
        m_has_last = true;
        m_count = 0;
        return servo_output{servo_action::acquired, frequency(), nanoseconds{offset}};
    }
    if (m_has_last && local <= m_last_local)
    {
        return servo_output{servo_action::ignored, frequency(), nanoseconds{0}};
    }
    if (m_has_last && !in.hold_integral)
    {
        const double mu = static_cast<double>(local - m_last_local) * 1e-9;
        const double tau = static_cast<double>(m_cfg.time_constant_s);
        const double theta = static_cast<double>(offset) * 1e-9;
        const double step = (mu <= tau) ? theta * mu / (4.0 * tau * tau) : theta / (4.0 * mu);
        m_freq_ppb = clamp(m_freq_ppb + step * 1e9, lim);
    }
    m_last_local = local;
    m_has_last = true;
    return servo_output{servo_action::updated, frequency(), nanoseconds{offset}};
}

} // namespace chronos::discipline
