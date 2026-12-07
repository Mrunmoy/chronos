// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/pps_reference.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/gnss/gps_time.hpp"

namespace chronos::gnss
{
namespace
{

[[nodiscard]] nanoseconds pulse_uncertainty(const pulse_error_budget& b,
                                            const pps_engine& e) noexcept
{
    const nanoseconds jitter = e.statistics().jitter_max;
    return core::saturating_add(core::saturating_add(b.source_uncertainty, b.capture_resolution),
                                jitter);
}

[[nodiscard]] bool budget_valid(const pulse_error_budget& b) noexcept
{
    return b.source_uncertainty.count() >= 0 && b.capture_resolution.count() >= 0 &&
           b.root_error.count() >= 0;
}

[[nodiscard]] constexpr int64_t abs64(int64_t v) noexcept
{
    return v < 0 ? -v : v;
}

} // namespace

// ── pps_time_reference ──────────────────────────────────────────

pps_time_reference::pps_time_reference(const pps_reference_config& config, const pps_config& pps,
                                       const matcher_config& matcher,
                                       std::span<pps_window_entry> window,
                                       sync::observation_sink& sink,
                                       const core::clock_reader* cross_check) noexcept
    : m_config(config)
    , m_engine(pps, window)
    , m_matcher(matcher, cross_check)
    , m_sink(sink)
{
}

errc pps_time_reference::config_status() const noexcept
{
    if (m_engine.config_status() != errc::ok || m_matcher.config_status() != errc::ok ||
        m_engine.config().period != m_matcher.config().period ||
        !budget_valid(m_config.budget) || m_config.message_uncertainty.count() < 0 ||
        m_config.message_latency.count() < 0 ||
        m_config.silence_timeout.count() <= 0)
    {
        return errc::invalid_argument;
    }
    return errc::ok;
}

void pps_time_reference::set_status(sync::reference_status s) noexcept
{
    if (s != m_status)
    {
        m_status = s;
        m_sink.on_reference_status(m_config.id, s);
    }
}

void pps_time_reference::update_status() noexcept
{
    if (!m_active)
    {
        return;
    }
    if (core::saturating_diff(m_now, m_last_activity) > m_config.silence_timeout)
    {
        set_status(sync::reference_status::unreachable);
    }
    else if (m_last_validity == fix_validity::invalid)
    {
        set_status(sync::reference_status::unsynchronised);
    }
    else if (m_matcher.state() == association_state::inconsistent)
    {
        set_status(sync::reference_status::invalid);
    }
    else if (m_observed && core::saturating_diff(m_now, m_last_observation) <= m_config.silence_timeout)
    {
        set_status(sync::reference_status::reachable);
    }
}

void pps_time_reference::report(const labelled_pulse& p) noexcept
{
    if (p.kind == label_kind::unlabelled)
    {
        return;
    }
    sync::time_observation o;
    o.source = m_config.id;
    o.kind = sync::reference_kind::pps;
    o.trust = m_config.trust;
    o.local = p.pulse.on_time;
    o.reference = p.label;
    o.uncertainty = pulse_uncertainty(m_config.budget, m_engine);
    o.root_error = m_config.budget.root_error;
    o.stratum = 0;
    o.leap = p.leap;
    o.derived = p.kind == label_kind::flywheel;
    if (p.gps_utc_valid)
    {
        o.tai_offset_valid = true;
        o.tai_offset_s = static_cast<int16_t>(p.gps_minus_utc_s + k_tai_minus_gps_s);
    }
    ++m_observations;
    m_observed = true;
    m_last_observation = m_now;
    m_sink.on_observation(o);
}

void pps_time_reference::drain() noexcept
{
    labelled_pulse p;
    while (m_matcher.pop(p))
    {
        report(p);
    }
    update_status();
}

pulse_verdict pps_time_reference::on_edge(const pps_capture& capture) noexcept
{
    if (config_status() != errc::ok)
    {
        return pulse_verdict::spurious;
    }
    const pps_result r = m_engine.on_edge(capture);
    if (r.verdict == pulse_verdict::anchored || r.verdict == pulse_verdict::accepted)
    {
        if (!m_active || r.pulse.on_time > m_now)
        {
            m_now = r.pulse.on_time;
        }
        m_active = true;
        m_last_activity = m_now;
        m_matcher.on_pulse(r.pulse);
        drain();
    }
    return r.verdict;
}

void pps_time_reference::on_message(const time_message& message) noexcept
{
    if (config_status() != errc::ok)
    {
        return;
    }
    if (!m_active || message.received > m_now)
    {
        m_now = message.received;
    }
    m_active = true;
    m_last_activity = m_now;
    m_last_validity = message.validity;
    const pps_state ps = m_engine.state();
    const bool no_pulses = ps == pps_state::idle || ps == pps_state::lost;
    if (m_config.emit_message_only && no_pulses && message.validity == fix_validity::valid &&
        !message.leap_second_label)
    {
        sync::time_observation o;
        o.source = m_config.id;
        o.kind = sync::reference_kind::gnss;
        o.trust = m_config.trust;
        o.local = core::saturating_add(message.received, -m_config.message_latency);
        o.reference = message.utc;
        o.uncertainty = m_config.message_uncertainty;
        o.root_error = m_config.budget.root_error;
        o.stratum = 0;
        o.leap = message.leap;
        o.derived = true; // message timing only; no pulse association
        if (message.gps_utc_valid)
        {
            o.tai_offset_valid = true;
            o.tai_offset_s = static_cast<int16_t>(message.gps_minus_utc_s + k_tai_minus_gps_s);
        }
        ++m_observations;
        m_observed = true;
        m_last_observation = m_now;
        m_sink.on_observation(o);
    }
    m_matcher.on_message(message);
    drain();
}

void pps_time_reference::service(monotonic_time now) noexcept
{
    if (config_status() != errc::ok)
    {
        return;
    }
    if (now > m_now)
    {
        m_now = now;
    }
    m_engine.service(now);
    m_matcher.service(now);
    drain();
}

// ── external_pulse_reference ────────────────────────────────────

external_pulse_reference::external_pulse_reference(const external_pulse_config& config,
                                                   const pps_config& pps,
                                                   std::span<pps_window_entry> window,
                                                   sync::observation_sink& sink,
                                                   const core::clock_reader* clock) noexcept
    : m_config(config)
    , m_engine(pps, window)
    , m_sink(sink)
    , m_clock(clock)
{
}

errc external_pulse_reference::config_status() const noexcept
{
    const int64_t p = m_engine.config().period.count();
    if (m_engine.config_status() != errc::ok || !budget_valid(m_config.budget) ||
        m_config.phase.count() < 0 || m_config.phase.count() >= p ||
        m_config.max_clock_error.count() < 0)
    {
        return errc::invalid_argument;
    }
    return errc::ok;
}

errc external_pulse_reference::anchor(uint32_t generation, uint64_t index,
                                      realtime_time label) noexcept
{
    if (m_engine.state() == pps_state::idle || generation != m_engine.last_pulse().generation)
    {
        return errc::stale;
    }
    m_anchored = true;
    m_anchor_generation = generation;
    m_anchor_index = index;
    m_anchor_label = label;
    return errc::ok;
}

void external_pulse_reference::set_status(sync::reference_status s) noexcept
{
    if (s != m_status)
    {
        m_status = s;
        m_sink.on_reference_status(m_config.id, s);
    }
}

result<realtime_time> external_pulse_reference::label_for(const pps_pulse& p) const noexcept
{
    const int64_t period = m_engine.config().period.count();
    if (m_anchored && m_anchor_generation == p.generation)
    {
        const auto di = static_cast<int64_t>(p.index) - static_cast<int64_t>(m_anchor_index);
        int64_t offset = 0;
        int64_t label = 0;
        if (core::mul_overflows(di, period, offset) ||
            core::add_overflows(m_anchor_label.time_since_epoch().count(), offset, label))
        {
            return errc::overflow;
        }
        return realtime_time{nanoseconds{label}};
    }
    if (m_clock == nullptr || m_config.max_clock_error.count() == 0)
    {
        return errc::unavailable;
    }
    const clock_quality q = m_clock->quality();
    const int64_t bound = m_config.max_clock_error.count() < period / 5 * 2
                              ? m_config.max_clock_error.count()
                              : period / 5 * 2;
    if (q.state != sync_state::synchronised || q.max_error.count() > bound)
    {
        return errc::unsynchronised;
    }
    const int64_t local = m_clock->to_realtime(p.on_time).time_since_epoch().count();
    const int64_t phase = m_config.phase.count();
    // Nearest grid point phase + k * period to the local estimate.
    const int64_t k = core::div_round(local - phase, period, rounding::nearest);
    int64_t grid = 0;
    if (core::mul_overflows(k, period, grid) || core::add_overflows(grid, phase, grid) ||
        abs64(grid - local) > period / 2)
    {
        return errc::out_of_range;
    }
    return realtime_time{nanoseconds{grid}};
}

pulse_verdict external_pulse_reference::on_edge(const pps_capture& capture) noexcept
{
    if (config_status() != errc::ok)
    {
        return pulse_verdict::spurious;
    }
    const pps_result r = m_engine.on_edge(capture);
    if (r.verdict != pulse_verdict::anchored && r.verdict != pulse_verdict::accepted)
    {
        return r.verdict;
    }
    if (r.verdict == pulse_verdict::anchored && m_anchored &&
        m_anchor_generation != r.pulse.generation)
    {
        m_anchored = false;
    }
    const result<realtime_time> label = label_for(r.pulse);
    if (!label.has_value())
    {
        set_status(sync::reference_status::unsynchronised);
        return r.verdict;
    }
    sync::time_observation o;
    o.source = m_config.id;
    o.kind = sync::reference_kind::external_pulse;
    o.trust = m_config.trust;
    o.local = r.pulse.on_time;
    o.reference = label.value();
    o.uncertainty = pulse_uncertainty(m_config.budget, m_engine);
    o.root_error = m_config.budget.root_error;
    o.stratum = 0;
    ++m_observations;
    set_status(sync::reference_status::reachable);
    m_sink.on_observation(o);
    return r.verdict;
}

void external_pulse_reference::service(monotonic_time now) noexcept
{
    if (config_status() != errc::ok)
    {
        return;
    }
    if (m_engine.service(now) == pps_state::lost)
    {
        m_anchored = false;
        set_status(sync::reference_status::unreachable);
    }
}

} // namespace chronos::gnss
