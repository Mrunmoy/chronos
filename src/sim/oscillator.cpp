// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/oscillator.hpp"

#include <algorithm>
#include <cmath>

namespace chronos::sim
{
namespace
{

constexpr int64_t k_ns_per_day = 86'400'000'000'000;
constexpr double k_y_scale = 0x1.0p48;

} // namespace

oscillator::oscillator(const oscillator_config& config)
    : m_config(config)
    , m_rw_sd(config.random_walk_ppm_per_sqrt_s * 1e-6 *
              std::sqrt(static_cast<double>(config.segment.count()) / 1e9))
    , m_rng(config.seed)
{
    if (config.nominal_hz == 0U || config.nominal_hz > 10'000'000'000ULL)
    {
        fatal("oscillator: nominal_hz must be in 1 Hz .. 10 GHz");
    }
    if (config.segment < std::chrono::microseconds{1} || config.segment > std::chrono::hours{1})
    {
        fatal("oscillator: segment must be in 1 us .. 1 h");
    }
    if (config.history_segments == 0U)
    {
        fatal("oscillator: history_segments must be positive");
    }
    for (std::size_t i = 1; i < config.temperature.size(); ++i)
    {
        if (config.temperature[i].at <= config.temperature[i - 1].at)
        {
            fatal("oscillator: temperature profile must be strictly increasing in time");
        }
    }
    const int64_t start = config.start.time_since_epoch().count();
    m_t_end = start;
    m_whole_end = config.initial_ticks;
}

errc oscillator::add_frequency_step(true_time at, double delta_ppm)
{
    const int64_t t = at.time_since_epoch().count();
    if (t < m_config.start.time_since_epoch().count())
    {
        return errc::invalid_argument;
    }
    if (t < m_t_end)
    {
        return errc::invalid_state;
    }
    m_steps[t] += delta_ppm * 1e-6;
    return errc::ok;
}

double oscillator::temperature_at(int64_t t_ns) const noexcept
{
    const auto& profile = m_config.temperature;
    if (profile.empty())
    {
        return m_config.turnover_c;
    }
    if (t_ns <= profile.front().at.time_since_epoch().count())
    {
        return profile.front().celsius;
    }
    if (t_ns >= profile.back().at.time_since_epoch().count())
    {
        return profile.back().celsius;
    }
    const auto next = std::upper_bound(profile.begin(), profile.end(), t_ns,
                                       [](int64_t t, const temperature_point& p)
                                       { return t < p.at.time_since_epoch().count(); });
    const auto prev = next - 1;
    const int64_t ta = prev->at.time_since_epoch().count();
    const int64_t tb = next->at.time_since_epoch().count();
    const double frac = static_cast<double>(t_ns - ta) / static_cast<double>(tb - ta);
    return prev->celsius + (next->celsius - prev->celsius) * frac;
}

double oscillator::y_for(int64_t t0, int64_t t1)
{
    const int64_t start = m_config.start.time_since_epoch().count();
    const int64_t mid = (t0 - start) + (t1 - t0) / 2;
    const double dt_c = temperature_at(t0 + (t1 - t0) / 2) - m_config.turnover_c;

    double y = m_config.offset_ppm * 1e-6;
    y += (m_config.aging_ppm_per_day * 1e-6) *
         (static_cast<double>(mid) / static_cast<double>(k_ns_per_day));
    y += (m_config.temp_linear_ppm_per_c * dt_c +
          m_config.temp_quadratic_ppm_per_c2 * (dt_c * dt_c)) *
         1e-6;
    y += m_rw;
    y += m_steps_sum;
    return y;
}

void oscillator::generate_next()
{
    const int64_t start = m_config.start.time_since_epoch().count();
    const int64_t seg = m_config.segment.count();
    const int64_t t0 = m_t_end;

    while (!m_steps.empty() && m_steps.begin()->first <= t0)
    {
        m_steps_sum += m_steps.begin()->second;
        m_steps.erase(m_steps.begin());
    }
    const int64_t rel = t0 - start;
    if (m_rw_sd != 0.0 && rel > 0 && rel % seg == 0)
    {
        m_rw += m_rng.normal(0.0, m_rw_sd);
    }
    int64_t t1 = start + (rel / seg + 1) * seg;
    if (!m_steps.empty() && m_steps.begin()->first < t1)
    {
        t1 = m_steps.begin()->first;
    }

    const double y = y_for(t0, t1);
    if (!(std::fabs(y) < 0.5))
    {
        fatal("oscillator: |frequency error| must stay below 0.5");
    }
    const int64_t y_q = round_to_i64(y * k_y_scale);
    const uint128 rate = static_cast<uint128>(m_config.nominal_hz) *
                         static_cast<uint128>((int64_t{1} << k_y_fraction_bits) + y_q);

    m_segments.push_back(segment{t0, t1, m_whole_end, m_rem_end, rate, y_q});
    if (m_segments.size() > m_config.history_segments)
    {
        m_segments.pop_front();
    }
    const uint128 total = m_rem_end + rate * static_cast<uint128>(t1 - t0);
    m_whole_end += static_cast<uint64_t>(total / k_denominator);
    m_rem_end = total % k_denominator;
    m_t_end = t1;
    ++m_generated;
}

void oscillator::generate_through(int64_t t_ns)
{
    while (m_t_end <= t_ns)
    {
        generate_next();
    }
}

const oscillator::segment& oscillator::find(int64_t t_ns)
{
    if (t_ns < m_config.start.time_since_epoch().count())
    {
        fatal("oscillator: time before oscillator start");
    }
    generate_through(t_ns);
    if (t_ns < m_segments.front().t0)
    {
        fatal("oscillator: time is older than the retained history");
    }
    if (t_ns >= m_segments.back().t0)
    {
        return m_segments.back();
    }
    const auto it = std::upper_bound(m_segments.begin(), m_segments.end(), t_ns,
                                     [](int64_t t, const segment& s) { return t < s.t0; });
    return *(it - 1);
}

uint64_t oscillator::ticks_at(true_time t)
{
    const int64_t t_ns = t.time_since_epoch().count();
    const segment& s = find(t_ns);
    const uint128 total = s.rem0 + s.rate * static_cast<uint128>(t_ns - s.t0);
    return s.whole0 + static_cast<uint64_t>(total / k_denominator);
}

true_time oscillator::time_at_ticks(uint64_t target)
{
    while (m_whole_end < target)
    {
        generate_next();
    }
    if (m_segments.empty())
    {
        return m_config.start;
    }
    const segment& first = m_segments.front();
    if (target <= first.whole0)
    {
        if (first.t0 == m_config.start.time_since_epoch().count() &&
            target <= m_config.initial_ticks)
        {
            return m_config.start;
        }
        fatal("oscillator: tick target is older than the retained history");
    }
    // Segments are in increasing phase; the target is reached inside the last segment that
    // starts below it.
    const auto it = std::partition_point(m_segments.begin(), m_segments.end(),
                                         [&](const segment& s) { return s.whole0 < target; });
    const segment& s = *(it - 1);
    // Smallest dt with rem0 + rate * dt >= (target - whole0) * denominator.
    const uint128 need = static_cast<uint128>(target - s.whole0) * k_denominator - s.rem0;
    const uint128 dt = (need + s.rate - 1U) / s.rate;
    return true_time{nanoseconds{s.t0 + static_cast<int64_t>(dt)}};
}

double oscillator::frequency_error_at(true_time t)
{
    return static_cast<double>(find(t.time_since_epoch().count()).y_q) / k_y_scale;
}

int64_t oscillator::nominal_ns_at(true_time t)
{
    const auto ticks = static_cast<uint128>(ticks_at(t));
    return static_cast<int64_t>(ticks * 1'000'000'000U / m_config.nominal_hz);
}

} // namespace chronos::sim
