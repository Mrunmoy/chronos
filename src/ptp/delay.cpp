// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/delay.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/u128.hpp"

namespace chronos::ptp
{
namespace
{

[[nodiscard]] uint64_t magnitude(int64_t v) noexcept
{
    return v < 0 ? (~static_cast<uint64_t>(v) + 1U) : static_cast<uint64_t>(v);
}

[[nodiscard]] nanoseconds sat(nanoseconds a, nanoseconds b) noexcept
{
    return core::saturating_add(a, b);
}

[[nodiscard]] result<nanoseconds> correction_ns(time_interval c) noexcept
{
    if (c.scaled_ns == time_interval::k_too_big)
    {
        return errc::out_of_range;
    }
    return c.to_ns();
}

// Halve twice the delay with its uncertainty and apply the negative-delay policy.
[[nodiscard]] result<path_delay> finish(int64_t twice_delay, nanoseconds uncertainty) noexcept
{
    const int64_t mean = core::div_round(twice_delay, 2, rounding::nearest);
    if (mean < 0)
    {
        if (-mean > uncertainty.count())
        {
            return errc::rejected;
        }
        return path_delay{nanoseconds{0}, uncertainty};
    }
    return path_delay{nanoseconds{mean}, uncertainty};
}

[[nodiscard]] nanoseconds half_sum_up(nanoseconds a, nanoseconds b) noexcept
{
    const nanoseconds s = sat(a, b);
    return nanoseconds{s.count() / 2 + (s.count() % 2)};
}

} // namespace

nanoseconds scale_by_ppb(nanoseconds a, uint32_t ppb) noexcept
{
    uint64_t rem = 0;
    bool overflowed = false;
    const uint64_t q = core::mul_div(magnitude(a.count()), ppb, 1'000'000'000U, rem, overflowed);
    if (overflowed || q >= static_cast<uint64_t>(INT64_MAX))
    {
        return nanoseconds::max();
    }
    return nanoseconds{static_cast<int64_t>(q) + (rem != 0U ? 1 : 0)};
}

result<path_delay> e2e_path_delay(const sync_sample& sync, const local_timestamp& t3, nanoseconds t4,
                                  time_interval c_resp, uint32_t frequency_tolerance_ppb) noexcept
{
    const auto c1 = correction_ns(sync.correction);
    const auto c3 = correction_ns(c_resp);
    if (!c1 || !c3)
    {
        return errc::out_of_range;
    }
    int64_t t1c = 0;
    int64_t t4c = 0;
    int64_t master_span = 0;
    int64_t local_span = 0;
    int64_t twice = 0;
    if (core::add_overflows(sync.t1.count(), c1.value().count(), t1c) ||
        core::sub_overflows(t4.count(), c3.value().count(), t4c) ||
        core::sub_overflows(t4c, t1c, master_span) ||
        core::sub_overflows(t3.time.time_since_epoch().count(),
                            sync.t2.time.time_since_epoch().count(), local_span) ||
        core::sub_overflows(master_span, local_span, twice))
    {
        return errc::overflow;
    }
    const nanoseconds rate_term = scale_by_ppb(nanoseconds{local_span}, frequency_tolerance_ppb);
    const nanoseconds unc = sat(half_sum_up(sync.t2.uncertainty, t3.uncertainty),
                                nanoseconds{rate_term.count() / 2 + (rate_term.count() % 2)});
    return finish(twice, unc);
}

result<path_delay> peer_link_delay(const local_timestamp& t1, nanoseconds t2, nanoseconds t3,
                                   const local_timestamp& t4, time_interval c,
                                   uint32_t frequency_tolerance_ppb) noexcept
{
    const auto cn = correction_ns(c);
    if (!cn)
    {
        return errc::out_of_range;
    }
    int64_t local_span = 0;
    int64_t remote_span = 0;
    int64_t twice = 0;
    if (core::sub_overflows(t4.time.time_since_epoch().count(), t1.time.time_since_epoch().count(),
                            local_span) ||
        core::sub_overflows(t3.count(), t2.count(), remote_span) ||
        core::sub_overflows(local_span, remote_span, twice) ||
        core::sub_overflows(twice, cn.value().count(), twice))
    {
        return errc::overflow;
    }
    const nanoseconds rate_term = scale_by_ppb(nanoseconds{local_span}, frequency_tolerance_ppb);
    const nanoseconds unc = sat(half_sum_up(t1.uncertainty, t4.uncertainty),
                                nanoseconds{rate_term.count() / 2 + (rate_term.count() % 2)});
    return finish(twice, unc);
}

result<master_time_sample> master_time_at_receive(const sync_sample& sync, const path_delay& delay,
                                                  nanoseconds asymmetry_bound) noexcept
{
    const auto c1 = correction_ns(sync.correction);
    if (!c1)
    {
        return errc::out_of_range;
    }
    int64_t m = 0;
    if (core::add_overflows(sync.t1.count(), c1.value().count(), m) ||
        core::add_overflows(m, delay.mean.count(), m))
    {
        return errc::overflow;
    }
    const nanoseconds asym = asymmetry_bound.count() < 0 ? delay.mean : asymmetry_bound;
    master_time_sample s;
    s.local = sync.t2.time;
    s.master = nanoseconds{m};
    s.uncertainty = sat(sat(sync.t2.uncertainty, delay.uncertainty), asym);
    return s;
}

// ── delay_median_filter ─────────────────────────────────────────

delay_median_filter::delay_median_filter(size_t length) noexcept
    : m_length(length == 0 ? 1 : (length > k_capacity ? k_capacity : length))
{
}

void delay_median_filter::reset() noexcept
{
    m_count = 0;
    m_next = 0;
}

void delay_median_filter::push(const path_delay& d) noexcept
{
    m_ring[m_next] = d;
    m_next = (m_next + 1) % m_length;
    if (m_count < m_length)
    {
        ++m_count;
    }
}

path_delay delay_median_filter::value() const noexcept
{
    std::array<path_delay, k_capacity> sorted{};
    for (size_t i = 0; i < m_count; ++i)
    {
        // Insertion sort by mean: m_count <= 16.
        size_t j = i;
        while (j > 0 && sorted[j - 1].mean > m_ring[i].mean)
        {
            sorted[j] = sorted[j - 1];
            --j;
        }
        sorted[j] = m_ring[i];
    }
    if (m_count == 0)
    {
        return {};
    }
    if ((m_count % 2U) == 1U)
    {
        return sorted[m_count / 2];
    }
    const path_delay& a = sorted[m_count / 2 - 1];
    const path_delay& b = sorted[m_count / 2];
    path_delay out;
    out.mean = nanoseconds{a.mean.count() + (b.mean.count() - a.mean.count()) / 2};
    out.uncertainty = a.uncertainty > b.uncertainty ? a.uncertainty : b.uncertainty;
    return out;
}

// ── peer_delay_initiator ────────────────────────────────────────

uint16_t peer_delay_initiator::begin_request() noexcept
{
    m_seq = m_next_seq++;
    m_active = true;
    m_t1_valid = false;
    m_resp_valid = false;
    m_fup_valid = false;
    m_one_step = false;
    m_complete = false;
    return m_seq;
}

void peer_delay_initiator::abandon() noexcept
{
    m_active = false;
    m_complete = false;
}

peer_delay_initiator::status peer_delay_initiator::on_request_sent(uint16_t sequence_id,
                                                                   const local_timestamp& t1) noexcept
{
    if (!m_active || sequence_id != m_seq || m_t1_valid)
    {
        return status::ignored;
    }
    m_t1 = t1;
    m_t1_valid = true;
    return evaluate();
}

peer_delay_initiator::status peer_delay_initiator::on_response(const message& resp,
                                                               const local_timestamp& t4) noexcept
{
    if (!m_active || resp.hdr.type != message_type::pdelay_resp || resp.port != m_own ||
        resp.hdr.sequence_id != m_seq)
    {
        return status::ignored;
    }
    if (m_resp_valid)
    {
        return status::multiple_responders;
    }
    const auto t2 = resp.timestamp.to_ns();
    if (!t2)
    {
        return status::ignored;
    }
    m_resp_valid = true;
    m_responder = resp.hdr.source;
    m_t4 = t4;
    m_t2 = t2.value();
    m_c_resp = resp.hdr.correction;
    m_one_step = !resp.hdr.has(flag::two_step);
    if (m_fup_valid && !m_one_step)
    {
        // A follow-up that arrived first must come from the same responder.
        if (m_responder_fup != m_responder)
        {
            m_fup_valid = false;
        }
    }
    return evaluate();
}

peer_delay_initiator::status peer_delay_initiator::on_response_follow_up(const message& fup) noexcept
{
    if (!m_active || fup.hdr.type != message_type::pdelay_resp_follow_up || fup.port != m_own ||
        fup.hdr.sequence_id != m_seq || m_fup_valid)
    {
        return status::ignored;
    }
    if (m_resp_valid && fup.hdr.source != m_responder)
    {
        return status::ignored;
    }
    const auto t3 = fup.timestamp.to_ns();
    if (!t3)
    {
        return status::ignored;
    }
    m_fup_valid = true;
    m_responder_fup = fup.hdr.source;
    m_t3 = t3.value();
    m_c_fup = fup.hdr.correction;
    return evaluate();
}

peer_delay_initiator::status peer_delay_initiator::evaluate() noexcept
{
    if (m_t1_valid && m_resp_valid && (m_one_step || m_fup_valid))
    {
        m_complete = true;
        return status::complete;
    }
    return status::pending;
}

result<path_delay> peer_delay_initiator::take(uint32_t frequency_tolerance_ppb) noexcept
{
    if (!m_complete)
    {
        return errc::invalid_state;
    }
    m_complete = false;
    m_active = false;
    if (m_one_step)
    {
        return peer_link_delay(m_t1, nanoseconds{0}, nanoseconds{0}, m_t4, m_c_resp,
                               frequency_tolerance_ppb);
    }
    int64_t c = 0;
    if (core::add_overflows(m_c_resp.scaled_ns, m_c_fup.scaled_ns, c) ||
        m_c_resp.scaled_ns == time_interval::k_too_big || m_c_fup.scaled_ns == time_interval::k_too_big)
    {
        return errc::out_of_range;
    }
    return peer_link_delay(m_t1, m_t2, m_t3, m_t4, time_interval{c}, frequency_tolerance_ppb);
}

} // namespace chronos::ptp
