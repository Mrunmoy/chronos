// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/pulse_matcher.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/detail/civil.hpp"
#include "chronos/core/arithmetic.hpp"

namespace chronos::gnss
{
namespace
{

constexpr int64_t k_ns_per_s = 1'000'000'000;
constexpr int64_t k_ns_per_day = core::detail::k_seconds_per_day * k_ns_per_s;

[[nodiscard]] constexpr int64_t abs64(int64_t v) noexcept
{
    return v < 0 ? -v : v;
}

} // namespace

errc pulse_matcher::validate(const matcher_config& c) noexcept
{
    const int64_t p = c.period.count();
    if (p <= 0 || c.min_delay.count() < 0 || c.max_delay < c.min_delay ||
        c.max_delay.count() >= p || c.confirm_count == 0U || c.delivery_grace.count() < 0 ||
        c.delivery_grace.count() >= p)
    {
        return errc::invalid_argument;
    }
    return errc::ok;
}

pulse_matcher::pulse_matcher(const matcher_config& config,
                             const core::clock_reader* cross_check) noexcept
    : m_config(config)
    , m_cross_check(cross_check)
    , m_config_status(validate(config))
{
}

void pulse_matcher::reset() noexcept
{
    m_pulse_count = 0;
    m_message_count = 0;
    m_out_head = 0;
    m_out_count = 0;
    m_have_now = false;
    m_have_last_pulse = false;
    m_has_base = false;
    m_confirmed = 0;
    m_alt_count = 0;
    m_flywheel_used = 0;
    m_has_last_label = false;
    m_leap_label_seen = false;
    m_has_announcement = false;
    m_have_prev_pulse = false;
    m_leap = leap_indicator::unknown;
    m_gps_utc_valid = false;
    m_state = association_state::none;
    m_stats = matcher_statistics{};
}

// ── queues ──────────────────────────────────────────────────────

void pulse_matcher::advance(monotonic_time t) noexcept
{
    if (!m_have_now || t > m_now)
    {
        m_now = t;
        m_have_now = true;
    }
}

void pulse_matcher::remove_pulse(std::size_t i) noexcept
{
    for (std::size_t j = i + 1U; j < m_pulse_count; ++j)
    {
        m_pulses[j - 1U] = m_pulses[j];
    }
    --m_pulse_count;
}

void pulse_matcher::remove_message(std::size_t i) noexcept
{
    for (std::size_t j = i + 1U; j < m_message_count; ++j)
    {
        m_messages[j - 1U] = m_messages[j];
    }
    --m_message_count;
}

void pulse_matcher::emit(const labelled_pulse& out) noexcept
{
    if (m_out_count == k_output_capacity)
    {
        m_out_head = (m_out_head + 1U) % k_output_capacity;
        --m_out_count;
        ++m_stats.dropped;
    }
    m_out[(m_out_head + m_out_count) % k_output_capacity] = out;
    ++m_out_count;
}

bool pulse_matcher::pop(labelled_pulse& out) noexcept
{
    if (m_out_count == 0U)
    {
        return false;
    }
    out = m_out[m_out_head];
    m_out_head = (m_out_head + 1U) % k_output_capacity;
    --m_out_count;
    return true;
}

// ── pairing ─────────────────────────────────────────────────────

bool pulse_matcher::in_window(const pps_pulse& p, const time_message& m) const noexcept
{
    const nanoseconds d = (m_config.relation == label_relation::message_follows_pulse)
                              ? core::saturating_diff(m.received, p.on_time)
                              : core::saturating_diff(p.on_time, m.received);
    return d >= m_config.min_delay && d <= m_config.max_delay;
}

void pulse_matcher::pair(pending_pulse& p, const time_message& m) noexcept
{
    if (!p.paired)
    {
        p.paired = true;
        p.message = m;
        ++m_stats.pairs;
        return;
    }
    if (p.message.utc == m.utc && p.message.validity == m.validity &&
        p.message.leap_second_label == m.leap_second_label)
    {
        ++m_stats.duplicate_messages;
        return;
    }
    if (!p.conflict)
    {
        ++m_stats.conflicting_messages;
    }
    p.conflict = true;
}

bool pulse_matcher::try_pair(const time_message& m) noexcept
{
    std::size_t found = k_pending_capacity;
    std::size_t candidates = 0;
    for (std::size_t i = 0; i < m_pulse_count; ++i)
    {
        if (in_window(m_pulses[i].pulse, m))
        {
            found = i;
            ++candidates;
        }
    }
    if (candidates == 0U)
    {
        return false;
    }
    if (candidates > 1U)
    {
        ++m_stats.ambiguous;
        return true;
    }
    pair(m_pulses[found], m);
    return true;
}

void pulse_matcher::on_pulse(const pps_pulse& p) noexcept
{
    if (m_config_status != errc::ok)
    {
        return;
    }
    if (p.generation != m_generation)
    {
        // Pending pulses of the old generation are finalised against the old base, then the
        // association restarts: pulse numbering no longer relates to the old base.
        while (m_pulse_count > 0U)
        {
            finalise(m_pulses[0]);
            remove_pulse(0);
        }
        m_generation = p.generation;
        m_has_base = false;
        m_confirmed = 0;
        m_alt_count = 0;
        m_flywheel_used = 0;
        m_state = association_state::none;
    }
    // Close windows that ended before this pulse first, so expiring messages are judged
    // against the pulses that preceded them.
    advance(p.on_time);
    finalise_due();
    if (m_pulse_count == k_pending_capacity)
    {
        finalise(m_pulses[0]);
        remove_pulse(0);
    }
    m_pulses[m_pulse_count++] = pending_pulse{p, false, false, {}};
    m_prev_pulse_time = m_last_pulse_time;
    m_have_prev_pulse = m_have_last_pulse;
    m_last_pulse_time = p.on_time;
    m_have_last_pulse = true;
    for (std::size_t i = 0; i < m_message_count;)
    {
        if (try_pair(m_messages[i]))
        {
            remove_message(i);
        }
        else
        {
            ++i;
        }
    }
}

void pulse_matcher::on_message(const time_message& m) noexcept
{
    if (m_config_status != errc::ok)
    {
        return;
    }
    if (m.leap != leap_indicator::unknown)
    {
        m_leap = m.leap;
    }
    if (m.gps_utc_valid)
    {
        m_gps_utc_valid = true;
        m_gps_minus_utc_s = m.gps_minus_utc_s;
    }
    if (!try_pair(m))
    {
        if (m_message_count == k_pending_capacity)
        {
            expire_message(m_messages[0]);
            remove_message(0);
        }
        m_messages[m_message_count++] = m;
    }
    advance(m.received);
    finalise_due();
}

void pulse_matcher::service(monotonic_time now) noexcept
{
    if (m_config_status != errc::ok)
    {
        return;
    }
    advance(now);
    finalise_due();
}

void pulse_matcher::finalise_due() noexcept
{
    const bool follows = m_config.relation == label_relation::message_follows_pulse;
    const nanoseconds pulse_wait =
        (follows ? m_config.max_delay : nanoseconds{0}) + m_config.delivery_grace;
    while (m_pulse_count > 0U && m_now >= core::saturating_add(m_pulses[0].pulse.on_time, pulse_wait))
    {
        finalise(m_pulses[0]);
        remove_pulse(0);
    }
    const nanoseconds message_wait =
        (follows ? nanoseconds{0} : m_config.max_delay) + m_config.delivery_grace;
    while (m_message_count > 0U && m_now >= core::saturating_add(m_messages[0].received, message_wait))
    {
        expire_message(m_messages[0]);
        remove_message(0);
    }
}

void pulse_matcher::expire_message(const time_message& m) noexcept
{
    ++m_stats.unpaired_messages;
    // Latest known pulse at or before the message.
    monotonic_time ref{};
    if (m_have_last_pulse && m_last_pulse_time <= m.received)
    {
        ref = m_last_pulse_time;
    }
    else if (m_have_prev_pulse && m_prev_pulse_time <= m.received)
    {
        ref = m_prev_pulse_time;
    }
    else
    {
        return;
    }
    const nanoseconds since = core::saturating_diff(m.received, ref);
    const bool late = (m_config.relation == label_relation::message_follows_pulse)
                          ? (since > m_config.max_delay && since < m_config.period)
                          : (since >= nanoseconds{0} && since < m_config.period);
    if (late)
    {
        ++m_stats.late_messages;
    }
}

// ── consistency ─────────────────────────────────────────────────

bool pulse_matcher::leap_shift_allowed(int64_t candidate_base, int64_t label_ns) const noexcept
{
    if (!m_has_last_label ||
        core::detail::floor_div(label_ns, k_ns_per_day) <= core::detail::floor_div(m_last_label_ns, k_ns_per_day))
    {
        return false;
    }
    // The announcement must have been made on the UTC day that just ended.
    const bool announced_yesterday =
        m_has_announcement &&
        m_announcement_day == core::detail::floor_div(label_ns, k_ns_per_day) - 1;
    if (candidate_base == m_base_ns - k_ns_per_s)
    {
        return m_leap_label_seen ||
               (announced_yesterday && m_announcement == leap_indicator::insert);
    }
    if (candidate_base == m_base_ns + k_ns_per_s)
    {
        return announced_yesterday && m_announcement == leap_indicator::remove;
    }
    return false;
}

bool pulse_matcher::cross_check_ok(const pps_pulse& p, int64_t label_ns) noexcept
{
    if (m_cross_check == nullptr)
    {
        return true;
    }
    const clock_quality q = m_cross_check->quality();
    const int64_t period = m_config.period.count();
    if (q.state != sync_state::synchronised || q.max_error.count() > period / 5 * 2)
    {
        return true; // no trustworthy independent opinion
    }
    const int64_t local = m_cross_check->to_realtime(p.on_time).time_since_epoch().count();
    int64_t diff = 0;
    if (core::sub_overflows(label_ns, local, diff) || abs64(diff) > period / 2)
    {
        ++m_stats.cross_check_failures;
        return false;
    }
    return true;
}

void pulse_matcher::finalise(const pending_pulse& p) noexcept
{
    labelled_pulse out;
    out.pulse = p.pulse;
    out.leap = m_leap;
    out.gps_utc_valid = m_gps_utc_valid;
    out.gps_minus_utc_s = m_gps_minus_utc_s;
    const int64_t period = m_config.period.count();
    const bool confirmed = m_has_base && m_confirmed >= m_config.confirm_count;

    if (p.conflict)
    {
        ++m_stats.unlabelled;
        emit(out);
        return;
    }
    if (!p.paired)
    {
        ++m_stats.missing_messages;
        int64_t offset = 0;
        int64_t label = 0;
        if (confirmed && m_state == association_state::confirmed &&
            m_flywheel_used < m_config.max_flywheel &&
            !core::mul_overflows(static_cast<int64_t>(p.pulse.index), period, offset) &&
            !core::add_overflows(m_base_ns, offset, label))
        {
            ++m_flywheel_used;
            ++m_stats.flywheel;
            out.kind = label_kind::flywheel;
            out.label = realtime_time{nanoseconds{label}};
        }
        else
        {
            ++m_stats.unlabelled;
        }
        emit(out);
        return;
    }

    const time_message& m = p.message;
    if (m.leap != leap_indicator::unknown)
    {
        out.leap = m.leap;
    }
    if (m.gps_utc_valid)
    {
        out.gps_utc_valid = true;
        out.gps_minus_utc_s = m.gps_minus_utc_s;
    }
    const bool usable = m.validity == fix_validity::valid ||
                        (m.validity == fix_validity::unknown && m_config.accept_unknown_validity);
    if (!usable)
    {
        ++m_stats.no_fix;
        ++m_stats.unlabelled;
        m_confirmed = 0;
        m_alt_count = 0;
        m_state = association_state::no_fix;
        emit(out);
        return;
    }
    if (m.leap_second_label)
    {
        ++m_stats.leap_labels_skipped;
        ++m_stats.unlabelled;
        m_leap_label_seen = true;
        emit(out);
        return;
    }
    const int64_t label_ns = m.utc.time_since_epoch().count();
    int64_t offset = 0;
    int64_t candidate = 0;
    if (core::mul_overflows(static_cast<int64_t>(p.pulse.index), period, offset) ||
        core::sub_overflows(label_ns, offset, candidate) || !cross_check_ok(p.pulse, label_ns))
    {
        ++m_stats.unlabelled;
        emit(out);
        return;
    }

    bool consistent = true;
    if (!m_has_base)
    {
        m_has_base = true;
        m_base_ns = candidate;
        m_confirmed = 1;
    }
    else if (candidate == m_base_ns)
    {
        m_confirmed = (m_confirmed == UINT32_MAX) ? m_confirmed : m_confirmed + 1U;
        m_alt_count = 0;
    }
    else if (leap_shift_allowed(candidate, label_ns))
    {
        m_base_ns = candidate;
        ++m_stats.leap_shifts;
        m_leap_label_seen = false;
        m_confirmed = (m_confirmed == UINT32_MAX) ? m_confirmed : m_confirmed + 1U;
        m_alt_count = 0;
    }
    else
    {
        ++m_stats.wrong_second;
        if (m_alt_count > 0U && candidate == m_alt_base_ns)
        {
            ++m_alt_count;
        }
        else
        {
            m_alt_base_ns = candidate;
            m_alt_count = 1;
        }
        if (m_alt_count >= m_config.confirm_count)
        {
            ++m_stats.rebased;
            m_base_ns = m_alt_base_ns;
            m_confirmed = m_alt_count;
            m_alt_count = 0;
        }
        else
        {
            consistent = false;
        }
    }
    m_last_label_ns = label_ns;
    m_has_last_label = true;
    if (m.leap == leap_indicator::insert || m.leap == leap_indicator::remove)
    {
        m_has_announcement = true;
        m_announcement = m.leap;
        m_announcement_day = core::detail::floor_div(label_ns, k_ns_per_day);
    }

    if (!consistent)
    {
        m_state = association_state::inconsistent;
        ++m_stats.unlabelled;
    }
    else if (m_confirmed >= m_config.confirm_count)
    {
        m_state = association_state::confirmed;
        m_flywheel_used = 0;
        ++m_stats.labelled;
        out.kind = label_kind::paired;
        out.label = m.utc;
    }
    else
    {
        m_state = association_state::confirming;
        ++m_stats.unlabelled;
    }
    emit(out);
}

} // namespace chronos::gnss
