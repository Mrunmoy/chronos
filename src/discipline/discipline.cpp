// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/discipline.hpp"

#include "chronos/discipline/detail/wide_math.hpp"
#include "chronos/discipline/intersection.hpp"

namespace chronos::discipline
{

namespace
{

constexpr uint64_t k_ns_per_s = 1'000'000'000U;
constexpr uint64_t k_scale = static_cast<uint64_t>(frequency_offset::k_scale);
// Jitter and frequency-uncertainty exponential averages use weight 1/4 and 1/8.
constexpr int64_t k_jitter_avg = 4;
constexpr int64_t k_wander_avg = 8;

// Phase (ns) accumulated by a frequency error @p rate (ppb << 16) over @p age_ns.
[[nodiscard]] int64_t drift_ns(int64_t rate, int64_t age_ns) noexcept
{
    return detail::mul_div_nearest(detail::abs_sat(rate), age_ns, k_ns_per_s * k_scale);
}

// aging * age^2 / 2 with aging in (ppb << 16) per hour.
[[nodiscard]] int64_t aging_ns(int64_t aging_per_hour, int64_t age_ns) noexcept
{
    if (aging_per_hour <= 0 || age_ns <= 0)
    {
        return 0;
    }
    const int64_t age_ms = age_ns / 1'000'000;
    // ns = a * t_s^2 / (2 * 3600 * 2^16) = a * t_ms^2 / (7200 * 2^16 * 1e6), in two steps.
    const int64_t partial = detail::mul_div_nearest(aging_per_hour, age_ms, 7200U * k_scale);
    return detail::mul_div_nearest(partial, age_ms, 1'000'000U);
}

[[nodiscard]] bool trust_at_least(trust_level t, trust_level min) noexcept
{
    return static_cast<uint8_t>(t) >= static_cast<uint8_t>(min);
}

[[nodiscard]] trust_level min_trust(trust_level a, trust_level b) noexcept
{
    return trust_at_least(a, b) ? b : a;
}

} // namespace

// ── construction ────────────────────────────────────────────────

discipline_engine::discipline_engine(clock_control& clock, servo& srv,
                                     std::span<reference_entry> table,
                                     const discipline_config& cfg) noexcept
    : m_clock(clock)
    , m_servo(srv)
    , m_table(table)
    , m_cfg(cfg)
{
}

errc discipline_engine::init() noexcept
{
    m_clock_max = m_clock.max_frequency().scaled_ppb;
    const servo_config sc{m_cfg.time_constant_s, frequency_offset{m_clock_max},
                          m_cfg.acquisition_samples, m_cfg.acquisition_min_span};
    if (m_table.empty() || m_table.size() > k_max_references || !ok(pi_servo::validate(sc)) ||
        m_cfg.max_slew.scaled_ppb <= 0 || m_cfg.service_interval <= nanoseconds::zero() ||
        m_cfg.step_threshold <= nanoseconds::zero() ||
        m_cfg.panic_threshold <= m_cfg.step_threshold || m_cfg.stepout < nanoseconds::zero() ||
        m_cfg.reference_timeout <= nanoseconds::zero() ||
        m_cfg.max_sample_age <= nanoseconds::zero() || m_cfg.outlier_mad_multiplier == 0U ||
        m_cfg.outlier_floor < nanoseconds::zero() || m_cfg.dispersion_rate.scaled_ppb < 0 ||
        m_cfg.frequency_uncertainty_floor.scaled_ppb < 0 || m_cfg.aging_per_hour.scaled_ppb < 0 ||
        m_cfg.target_max_error <= nanoseconds::zero() ||
        m_cfg.holdover_max_error <= nanoseconds::zero() ||
        m_cfg.holdover_max_duration <= nanoseconds::zero())
    {
        return errc::invalid_argument;
    }
    for (reference_entry& e : m_table)
    {
        e = reference_entry{};
    }
    m_slewer =
        slewer(slewer_config{m_cfg.time_constant_s, m_cfg.max_slew, frequency_offset{m_clock_max}});
    const int64_t now = now_ns();
    const frequency_offset f{detail::clamp_symmetric(m_clock.frequency().scaled_ppb, m_clock_max)};
    m_servo.reset(f, false);
    m_slewer.reset(nanoseconds{now}, f);
    m_applied_frequency = m_clock.frequency().scaled_ppb;
    m_realtime_set = m_clock.quality().state != sync_state::uninitialised;
    m_state = m_realtime_set ? sync_state::unsynchronised : sync_state::uninitialised;
    m_freq_uncertainty = m_clock_max;
    apply_frequency();
    publish(now);
    return errc::ok;
}

// ── helpers ─────────────────────────────────────────────────────

int64_t discipline_engine::now_ns() const noexcept
{
    return m_clock.monotonic_now().time_since_epoch().count();
}

int64_t discipline_engine::frame_at(int64_t t) const noexcept
{
    return detail::add_sat(m_steps_total, m_slewer.applied_at(nanoseconds{t}).count());
}

std::size_t discipline_engine::find(sync::reference_id id) const noexcept
{
    for (std::size_t i = 0; i < m_table.size(); ++i)
    {
        if (m_table[i].in_use && m_table[i].id == id)
        {
            return i;
        }
    }
    return k_none;
}

bool discipline_engine::usable_status(sync::reference_status s) const noexcept
{
    return s == sync::reference_status::reachable || s == sync::reference_status::rate_limited;
}

std::size_t discipline_engine::find_or_allocate(sync::reference_id id) noexcept
{
    const std::size_t existing = find(id);
    if (existing != k_none)
    {
        return existing;
    }
    std::size_t victim = k_none;
    for (std::size_t i = 0; i < m_table.size(); ++i)
    {
        if (!m_table[i].in_use)
        {
            victim = i;
            break;
        }
    }
    if (victim == k_none)
    {
        // Safe replacement: only an unpinned, unselected entry that cannot be used, oldest
        // first, gives way to a new reference.
        const int64_t now = now_ns();
        for (std::size_t i = 0; i < m_table.size(); ++i)
        {
            reference_entry& e = m_table[i];
            assess(e, now);
            if (e.pinned || i == m_selected || e.health == reference_health::usable)
            {
                continue;
            }
            if (victim == k_none || e.last_seen < m_table[victim].last_seen)
            {
                victim = i;
            }
        }
        if (victim == k_none)
        {
            return k_none;
        }
    }
    m_table[victim] = reference_entry{};
    m_table[victim].in_use = true;
    m_table[victim].id = id;
    return victim;
}

void discipline_engine::assess(reference_entry& e, int64_t now) const noexcept
{
    if (!e.has_sample)
    {
        e.health = reference_health::no_sample;
    }
    else if (!usable_status(e.status))
    {
        e.health = (e.status == sync::reference_status::unsynchronised)
                       ? reference_health::unsynchronised
                       : reference_health::unreachable;
    }
    else if (!trust_at_least(e.trust, m_cfg.min_trust))
    {
        e.health = reference_health::untrusted;
    }
    else if (now - e.last_local.count() > m_cfg.reference_timeout.count())
    {
        e.health = reference_health::stale;
    }
    else
    {
        e.health = reference_health::usable;
    }
}

// ── references ──────────────────────────────────────────────────

errc discipline_engine::register_reference(sync::reference_id id, sync::reference_kind kind,
                                           trust_level trust_limit) noexcept
{
    const std::size_t i = find_or_allocate(id);
    if (i == k_none)
    {
        return errc::no_resources;
    }
    m_table[i].pinned = true;
    m_table[i].kind = kind;
    m_table[i].trust_limit = trust_limit;
    m_table[i].trust = min_trust(m_table[i].trust, trust_limit);
    return errc::ok;
}

errc discipline_engine::remove_reference(sync::reference_id id) noexcept
{
    const std::size_t i = find(id);
    if (i == k_none)
    {
        return errc::not_found;
    }
    const int64_t now = now_ns();
    if (i == m_selected)
    {
        on_selection_lost(now);
    }
    m_table[i] = reference_entry{};
    reselect(now);
    apply_frequency();
    publish(now);
    return errc::ok;
}

void discipline_engine::on_reference_status(sync::reference_id source,
                                            sync::reference_status status) noexcept
{
    const std::size_t i = find_or_allocate(source);
    if (i == k_none)
    {
        ++m_stats.table_full;
        return;
    }
    m_table[i].status = status;
    const int64_t now = now_ns();
    m_slewer.settle(nanoseconds{now});
    reselect(now);
    apply_frequency();
    publish(now);
}

// ── selection ───────────────────────────────────────────────────

void discipline_engine::reselect(int64_t now) noexcept
{
    std::array<offset_interval, k_max_references> intervals{};
    std::array<std::size_t, k_max_references> index{};
    uint32_t n = 0;
    trust_level top = trust_level::untrusted;
    const int64_t frame_now = frame_at(now);
    for (std::size_t i = 0; i < m_table.size(); ++i)
    {
        reference_entry& e = m_table[i];
        if (!e.in_use)
        {
            continue;
        }
        assess(e, now);
        if (e.health != reference_health::usable)
        {
            continue;
        }
        const int64_t center = e.last_frame_value - frame_now;
        const int64_t radius =
            detail::add_sat(e.last_error.count(),
                            drift_ns(m_cfg.dispersion_rate.scaled_ppb, now - e.last_local.count()));
        intervals[n] =
            offset_interval{detail::add_sat(center, -radius), detail::add_sat(center, radius)};
        index[n] = i;
        top = trust_at_least(e.trust, top) ? e.trust : top;
        ++n;
    }

    if (n == 0U)
    {
        m_inconsistent = false;
        on_selection_lost(now);
        return;
    }

    // Truechimers: the majority clique of all candidates; failing that, of the highest trust
    // tier alone (policy: prefer local_authority / authenticated on disagreement).
    std::array<bool, k_max_references> truechimer{};
    intersection_result res = intersect(std::span<const offset_interval>(intervals.data(), n));
    bool decided = res.majority(n);
    if (decided)
    {
        for (uint32_t k = 0; k < n; ++k)
        {
            truechimer[k] = intervals[k].contains(res.point);
        }
    }
    else
    {
        std::array<offset_interval, k_max_references> tier{};
        std::array<uint32_t, k_max_references> tier_index{};
        uint32_t m = 0;
        for (uint32_t k = 0; k < n; ++k)
        {
            if (m_table[index[k]].trust == top)
            {
                tier[m] = intervals[k];
                tier_index[m] = k;
                ++m;
            }
        }
        if (m < n)
        {
            res = intersect(std::span<const offset_interval>(tier.data(), m));
            decided = res.majority(m);
            for (uint32_t j = 0; decided && j < m; ++j)
            {
                truechimer[tier_index[j]] = tier[j].contains(res.point);
            }
        }
    }

    if (!decided)
    {
        if (!m_inconsistent)
        {
            ++m_stats.inconsistent;
        }
        m_inconsistent = true;
        on_selection_lost(now);
        return;
    }
    m_inconsistent = false;

    std::size_t best = k_none;
    int64_t best_radius = 0;
    int64_t current_radius = 0;
    bool current_ok = false;
    for (uint32_t k = 0; k < n; ++k)
    {
        reference_entry& e = m_table[index[k]];
        if (!truechimer[k])
        {
            if (e.health != reference_health::falseticker)
            {
                ++m_stats.falsetickers;
            }
            e.health = reference_health::falseticker;
            continue;
        }
        const int64_t radius = intervals[k].high - intervals[k].low;
        if (index[k] == m_selected)
        {
            current_ok = true;
            current_radius = radius;
        }
        const bool better = best == k_none || !trust_at_least(m_table[best].trust, e.trust) ||
                            (e.trust == m_table[best].trust && radius < best_radius);
        if (better)
        {
            best = index[k];
            best_radius = radius;
        }
    }

    std::size_t chosen = best;
    if (current_ok && best != m_selected)
    {
        // Hysteresis: keep a working selection unless the candidate is more trusted or has
        // less than half its error bound.
        const reference_entry& cur = m_table[m_selected];
        const reference_entry& cand = m_table[best];
        const bool more_trusted = !trust_at_least(cur.trust, cand.trust);
        const bool much_better = cand.trust == cur.trust && best_radius * 2 < current_radius;
        if (!more_trusted && !much_better)
        {
            chosen = m_selected;
        }
    }
    if (chosen != m_selected)
    {
        if (m_selected != k_none)
        {
            ++m_stats.selection_changes;
        }
        m_selected = chosen;
    }
    m_holdover = false;
}

void discipline_engine::on_selection_lost(int64_t now) noexcept
{
    if (m_selected == k_none)
    {
        return;
    }
    m_selected = k_none;
    m_spike = false;
    if (m_servo.mode() == servo_mode::tracking && m_have_update && !m_holdover)
    {
        m_holdover = true;
        m_holdover_start = now;
        ++m_stats.holdover_entries;
    }
}

// ── observations ────────────────────────────────────────────────

void discipline_engine::on_observation(const sync::time_observation& obs) noexcept
{
    ++m_stats.observations;
    const int64_t now = now_ns();
    const int64_t local = obs.local.time_since_epoch().count();
    if (obs.uncertainty < nanoseconds::zero() || obs.root_error < nanoseconds::zero() ||
        obs.delay < nanoseconds::zero() || local > now || local < 0)
    {
        ++m_stats.rejected_malformed;
        return;
    }
    if (now - local > m_cfg.max_sample_age.count())
    {
        ++m_stats.rejected_stale;
        return;
    }
    const std::size_t i = find_or_allocate(obs.source);
    if (i == k_none)
    {
        ++m_stats.table_full;
        return;
    }
    reference_entry& e = m_table[i];
    e.last_seen = nanoseconds{now};
    if (!e.pinned)
    {
        e.kind = obs.kind;
    }
    if (e.status == sync::reference_status::inactive ||
        e.status == sync::reference_status::unreachable)
    {
        // Data arriving is evidence of reachability; refusals and invalid/unsynchronised
        // reports stay until the producer clears them.
        e.status = sync::reference_status::reachable;
    }
    const trust_level trust = min_trust(obs.trust, e.trust_limit);
    if (!trust_at_least(trust, m_cfg.min_trust))
    {
        ++m_stats.rejected_untrusted;
        ++e.rejected;
        return;
    }
    if (obs.stratum >= 16U || e.status == sync::reference_status::unsynchronised)
    {
        ++m_stats.rejected_unsynchronised;
        ++e.rejected;
        return;
    }
    if (obs.total_error() > m_cfg.max_sample_error)
    {
        ++m_stats.rejected_error_bound;
        ++e.rejected;
        return;
    }
    if (e.has_sample && local <= e.last_local.count())
    {
        ++m_stats.rejected_stale;
        ++e.rejected;
        return;
    }

    m_slewer.settle(nanoseconds{now});
    const int64_t offset =
        detail::add_sat(obs.reference.time_since_epoch().count(),
                        -m_clock.to_realtime(obs.local).time_since_epoch().count());
    const int64_t frame_value = detail::add_sat(offset, frame_at(local));
    const int64_t floor =
        detail::add_sat(detail::add_sat(obs.uncertainty.count(), obs.uncertainty.count()),
                        m_cfg.outlier_floor.count());
    const outlier_filter::verdict v =
        e.filter.judge_and_insert(frame_value, floor, m_cfg.outlier_mad_multiplier);
    if (v.outlier)
    {
        ++m_stats.rejected_outlier;
        ++e.rejected;
        return;
    }

    ++m_stats.accepted;
    ++e.accepted;
    e.has_sample = true;
    e.trust = trust;
    e.last_local = nanoseconds{local};
    e.last_offset = nanoseconds{offset};
    e.last_frame_value = frame_value;
    e.last_error = obs.total_error();
    e.last_root_error = obs.root_error;
    e.leap = obs.leap;
    e.tai_offset_valid = obs.tai_offset_valid;
    e.tai_offset_s = obs.tai_offset_s;
    e.stratum = obs.stratum;
    if (!m_have_first_sample)
    {
        m_have_first_sample = true;
        m_first_sample = now;
    }

    reselect(now);
    if (m_selected == i)
    {
        process(obs, offset, now);
    }
    apply_frequency();
    publish(now);
}

bool discipline_engine::may_step(int64_t delta) const noexcept
{
    if (delta < 0 && !m_cfg.allow_backward_step)
    {
        return false;
    }
    switch (m_cfg.steps)
    {
        case step_mode::never: return false;
        case step_mode::initial_only: return !m_ever_tracked;
        case step_mode::always: return true;
    }
    return false;
}

bool discipline_engine::step(int64_t delta, int64_t now) noexcept
{
    const errc e = m_clock.step_realtime(nanoseconds{delta});
    if (!ok(e))
    {
        ++m_stats.steps_refused;
        return false;
    }
    ++m_stats.steps;
    m_steps_total = detail::add_sat(m_steps_total, delta);
    m_servo.notify_step();
    m_slewer.set_pending(nanoseconds{now}, nanoseconds{0});
    m_acq_started = false;
    m_spike = false;
    return true;
}

void discipline_engine::record_update(const sync::time_observation& obs, int64_t offset) noexcept
{
    m_update_local = obs.local.time_since_epoch().count();
    m_last_offset = offset;
    m_sample_error = obs.total_error().count();
    m_root_error = obs.root_error.count();
    m_have_update = true;
    m_trust = min_trust(obs.trust, m_table[m_selected].trust_limit);
    m_leap = obs.leap;
    m_stratum = obs.stratum;
    if (obs.tai_offset_valid && obs.tai_offset_s >= 0 && obs.tai_offset_s != m_tai_offset)
    {
        if (ok(m_clock.set_tai_offset(obs.tai_offset_s)))
        {
            m_tai_offset = obs.tai_offset_s;
        }
    }
}

void discipline_engine::process(const sync::time_observation& obs, int64_t offset,
                                int64_t now) noexcept
{
    const int64_t local = obs.local.time_since_epoch().count();
    // Offset as it stands now: slewing since the measurement already removed part of it.
    const int64_t slewed_since = m_slewer.applied_at(nanoseconds{now}).count() -
                                 m_slewer.applied_at(obs.local.time_since_epoch()).count();
    const int64_t offset_now = detail::add_sat(offset, -slewed_since);
    const int64_t magnitude = detail::abs_sat(offset);

    if (!m_realtime_set)
    {
        if (m_cfg.panic_on_first_set && magnitude > m_cfg.panic_threshold.count())
        {
            ++m_stats.rejected_panic;
            m_panic = true;
            return;
        }
        // First establishment of realtime is always a step (never a 50-year slew).
        if (step(offset_now, now))
        {
            m_realtime_set = true;
            m_panic = false;
            record_update(obs, 0);
            m_sample_error = obs.total_error().count();
        }
        return;
    }
    if (magnitude > m_cfg.panic_threshold.count())
    {
        ++m_stats.rejected_panic;
        m_panic = true;
        return;
    }
    m_panic = false;

    bool hold = false;
    if (magnitude > m_cfg.step_threshold.count())
    {
        if (m_ever_tracked && m_servo.mode() == servo_mode::tracking)
        {
            // RFC 5905 SPIK: a large offset must persist for stepout before acting on it.
            if (!m_spike)
            {
                m_spike = true;
                m_spike_start = local;
            }
            if (local - m_spike_start < m_cfg.stepout.count())
            {
                ++m_stats.spikes;
                return;
            }
        }
        if (may_step(offset_now) && step(offset_now, now))
        {
            record_update(obs, 0);
            return;
        }
        // Slew instead: the correction will be rate-limited, so do not integrate it.
        hold = true;
    }
    m_spike = false;

    const bool saturated = m_slewer.take_saturated();
    const servo_output out = m_servo.update(
        servo_input{obs.local.time_since_epoch(), nanoseconds{offset}, hold || saturated});
    switch (out.action)
    {
        case servo_action::ignored: return;
        case servo_action::collected:
        {
            if (!m_acq_started)
            {
                m_acq_started = true;
                m_acq_first_local = local;
            }
            else
            {
                const int64_t d = detail::abs_sat(offset - m_last_offset);
                m_jitter += (d - m_jitter) / k_jitter_avg;
            }
            record_update(obs, offset);
            return;
        }
        case servo_action::acquired:
        case servo_action::updated: break;
    }

    ++m_stats.servo_updates;
    const int64_t interval = local - m_update_local;
    const int64_t d = detail::abs_sat(offset - m_last_offset);
    if (m_have_update)
    {
        m_jitter += (d - m_jitter) / k_jitter_avg;
    }
    const int64_t df = detail::abs_sat(out.frequency.scaled_ppb - m_last_frequency);
    if (out.action == servo_action::acquired)
    {
        // Two-point bound of a fit over the acquisition span with per-sample error ~ jitter.
        const int64_t span = (local - m_acq_first_local > 0) ? local - m_acq_first_local : 1;
        m_freq_uncertainty = detail::mul_div_nearest(
            2 * m_jitter, static_cast<int64_t>(k_ns_per_s * k_scale), static_cast<uint64_t>(span));
        m_acq_started = false;
    }
    else if (m_ever_tracked && interval > 0)
    {
        // A loop update of df over interval mu reflects a residual frequency error of about
        // df * tau / mu (the loop spreads a correction over ~tau); at least 4x for FLL steps.
        const int64_t tau = int64_t{m_cfg.time_constant_s} * static_cast<int64_t>(k_ns_per_s);
        int64_t factor = tau / interval;
        factor = (factor < 4) ? 4 : ((factor > 256) ? 256 : factor);
        const int64_t sample = detail::mul_div_nearest(df, factor, 1U);
        m_freq_uncertainty += (sample - m_freq_uncertainty) / k_wander_avg;
    }
    if (m_freq_uncertainty < m_cfg.frequency_uncertainty_floor.scaled_ppb)
    {
        m_freq_uncertainty = m_cfg.frequency_uncertainty_floor.scaled_ppb;
    }
    m_last_frequency = out.frequency.scaled_ppb;
    m_ever_tracked = true;
    record_update(obs, offset);
    apply_base(now);
    m_slewer.set_pending(nanoseconds{now}, nanoseconds{offset_now});
}

// ── steering ────────────────────────────────────────────────────

void discipline_engine::apply_base(int64_t now) noexcept
{
    const int64_t base = detail::clamp_symmetric(
        detail::add_sat(m_servo.frequency().scaled_ppb, m_temp_correction), m_clock_max);
    m_slewer.set_base(nanoseconds{now}, frequency_offset{base});
}

void discipline_engine::apply_frequency() noexcept
{
    const int64_t f = m_slewer.output().scaled_ppb;
    if (f == m_applied_frequency)
    {
        return;
    }
    if (ok(m_clock.set_frequency(frequency_offset{f})))
    {
        m_applied_frequency = f;
    }
    else
    {
        ++m_stats.frequency_errors;
    }
}

errc discipline_engine::slew_realtime(nanoseconds delta) noexcept
{
    if (!m_realtime_set)
    {
        return errc::invalid_state;
    }
    if (m_selected != k_none)
    {
        return errc::busy;
    }
    const int64_t now = now_ns();
    m_slewer.settle(nanoseconds{now});
    const nanoseconds pending = m_slewer.pending_at(nanoseconds{now});
    m_slewer.set_pending(nanoseconds{now},
                         nanoseconds{detail::add_sat(pending.count(), delta.count())}, true);
    apply_frequency();
    return errc::ok;
}

monotonic_time discipline_engine::service() noexcept
{
    const int64_t now = now_ns();
    m_slewer.settle(nanoseconds{now});
    if (m_sensor != nullptr)
    {
        const result<int32_t> t = m_sensor->read_mdegc();
        if (t)
        {
            m_temperature = t.value();
            m_temperature_valid = true;
            m_temp_correction = m_model.correction(t.value()).scaled_ppb;
            apply_base(now);
        }
        else
        {
            ++m_stats.temperature_errors;
        }
    }
    reselect(now);
    if (m_holdover)
    {
        const bounds b = error_bounds(now);
        if (b.max_error > m_cfg.holdover_max_error ||
            now - m_holdover_start > m_cfg.holdover_max_duration.count())
        {
            m_holdover = false;
            ++m_stats.holdover_expiries;
        }
    }
    apply_frequency();
    publish(now);
    const int64_t periodic = detail::add_sat(now, m_cfg.service_interval.count());
    const int64_t slew_event = m_slewer.next_event().count();
    return monotonic_time{
        nanoseconds{(slew_event < periodic && slew_event > now) ? slew_event : periodic}};
}

// ── calibration and temperature ─────────────────────────────────

void discipline_engine::set_temperature_compensation(temperature_sensor* sensor,
                                                     const temperature_model& model) noexcept
{
    m_sensor = sensor;
    m_model = model;
    if (sensor == nullptr)
    {
        m_temp_correction = 0;
        m_temperature_valid = false;
    }
    const int64_t now = now_ns();
    m_slewer.settle(nanoseconds{now});
    apply_base(now);
    apply_frequency();
}

result<calibration_record> discipline_engine::export_calibration() const noexcept
{
    if (!m_ever_tracked)
    {
        return errc::unsynchronised;
    }
    calibration_record r{};
    r.frequency = m_slewer.base();
    r.frequency_uncertainty = frequency_offset{m_freq_uncertainty};
    r.temperature_mdegc = m_temperature;
    r.temperature_valid = m_temperature_valid && m_sensor != nullptr;
    r.timestamp = m_clock.to_realtime(m_clock.monotonic_now());
    return r;
}

errc discipline_engine::import_calibration(const calibration_record& rec) noexcept
{
    if (m_selected != k_none)
    {
        return errc::invalid_state;
    }
    if (rec.frequency.scaled_ppb > m_clock_max || rec.frequency.scaled_ppb < -m_clock_max ||
        rec.frequency_uncertainty.scaled_ppb < 0)
    {
        return errc::out_of_range;
    }
    // The servo holds the part the temperature model does not explain.
    int64_t servo_freq = rec.frequency.scaled_ppb;
    if (m_sensor != nullptr && rec.temperature_valid)
    {
        servo_freq -= m_model.correction(rec.temperature_mdegc).scaled_ppb;
    }
    m_servo.reset(frequency_offset{detail::clamp_symmetric(servo_freq, m_clock_max)}, true);
    m_freq_uncertainty = rec.frequency_uncertainty.scaled_ppb;
    if (m_freq_uncertainty < m_cfg.frequency_uncertainty_floor.scaled_ppb)
    {
        m_freq_uncertainty = m_cfg.frequency_uncertainty_floor.scaled_ppb;
    }
    m_last_frequency = m_servo.frequency().scaled_ppb;
    m_have_update = false;
    const int64_t now = now_ns();
    m_slewer.settle(nanoseconds{now});
    apply_base(now);
    apply_frequency();
    publish(now);
    return errc::ok;
}

// ── quality ─────────────────────────────────────────────────────

discipline_engine::bounds discipline_engine::error_bounds(int64_t now) const noexcept
{
    if (!m_have_update)
    {
        return bounds{nanoseconds::max(), nanoseconds::max()};
    }
    const int64_t age = (now > m_update_local) ? now - m_update_local : 0;
    const int64_t pending = (m_servo.mode() == servo_mode::tracking && m_ever_tracked)
                                ? detail::abs_sat(m_slewer.pending_at(nanoseconds{now}).count())
                                : detail::abs_sat(m_last_offset);
    // Until a frequency estimate exists the clock may be off by its full tolerance.
    const int64_t rate = m_ever_tracked ? m_cfg.dispersion_rate.scaled_ppb : m_clock_max;
    const int64_t aging = aging_ns(m_cfg.aging_per_hour.scaled_ppb, age);
    int64_t max_e = detail::add_sat(pending, m_sample_error);
    max_e = detail::add_sat(max_e, drift_ns(rate, age));
    max_e = detail::add_sat(max_e, aging);
    int64_t est = detail::add_sat(pending, m_jitter);
    est = detail::add_sat(est, m_root_error);
    est = detail::add_sat(est, drift_ns(m_ever_tracked ? m_freq_uncertainty : m_clock_max, age));
    est = detail::add_sat(est, aging);
    if (est > max_e)
    {
        max_e = est;
    }
    return bounds{nanoseconds{max_e}, nanoseconds{est}};
}

sync_state discipline_engine::derive_state(const bounds& b) const noexcept
{
    if (!m_realtime_set)
    {
        return m_panic ? sync_state::faulted : sync_state::uninitialised;
    }
    if (m_panic || m_inconsistent)
    {
        return sync_state::faulted;
    }
    if (m_selected != k_none)
    {
        if (m_servo.mode() != servo_mode::tracking || !m_ever_tracked)
        {
            return sync_state::acquiring;
        }
        if (b.max_error <= m_cfg.target_max_error)
        {
            return sync_state::synchronised;
        }
        return m_was_synchronised ? sync_state::degraded : sync_state::acquiring;
    }
    return m_holdover ? sync_state::holdover : sync_state::unsynchronised;
}

void discipline_engine::publish(int64_t now) noexcept
{
    const bounds b = error_bounds(now);
    const sync_state s = derive_state(b);
    if (s == sync_state::synchronised)
    {
        m_was_synchronised = true;
        if (m_convergence < 0 && m_have_first_sample)
        {
            m_convergence = now - m_first_sample;
        }
    }
    else if (s != sync_state::degraded)
    {
        m_was_synchronised = false;
    }
    m_state = s;

    clock_quality q{};
    q.state = s;
    const bool locked = s == sync_state::synchronised || s == sync_state::degraded ||
                        s == sync_state::holdover || s == sync_state::acquiring;
    q.trust = locked ? m_trust : trust_level::untrusted;
    q.leap = locked ? m_leap : leap_indicator::unknown;
    if (!locked)
    {
        q.stratum = 16;
    }
    else if (m_selected != k_none)
    {
        q.stratum = m_table[m_selected].stratum;
    }
    else
    {
        q.stratum = m_stratum; // holdover: selection cleared, keep last stratum
    }
    if (s == sync_state::uninitialised)
    {
        q.max_error = nanoseconds::max();
        q.est_error = nanoseconds::max();
    }
    else
    {
        q.max_error = b.max_error;
        q.est_error = b.est_error;
    }
    m_clock.set_quality(q);
}

discipline_status discipline_engine::status() const noexcept
{
    const int64_t now = now_ns();
    const bounds b = error_bounds(now);
    discipline_status st{};
    st.state = m_state;
    st.has_selection = m_selected != k_none;
    st.selected = st.has_selection ? m_table[m_selected].id : sync::reference_id{0};
    st.servo = m_servo.mode();
    st.last_offset = nanoseconds{m_last_offset};
    st.frequency = m_slewer.base();
    st.temperature_correction = frequency_offset{m_temp_correction};
    st.slew = m_slewer.slew_rate();
    st.pending_phase = m_slewer.pending_at(nanoseconds{now});
    st.jitter = nanoseconds{m_jitter};
    st.frequency_uncertainty = frequency_offset{m_freq_uncertainty};
    st.max_error = b.max_error;
    st.est_error = b.est_error;
    st.since_update = m_have_update ? nanoseconds{now - m_update_local} : nanoseconds::max();
    st.convergence_time = nanoseconds{m_convergence};
    return st;
}

} // namespace chronos::discipline
