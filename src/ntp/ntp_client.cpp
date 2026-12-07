// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/ntp_client.hpp"

#include "chronos/core/arithmetic.hpp"

namespace chronos::ntp
{
namespace
{

nanoseconds half(nanoseconds v) noexcept
{
    return nanoseconds{v.count() / 2};
}

trust_level weaker(trust_level a, trust_level b) noexcept
{
    return (static_cast<uint8_t>(a) < static_cast<uint8_t>(b)) ? a : b;
}

uint32_t ipv4_refid(const sync::endpoint& e) noexcept
{
    if (e.fam != sync::endpoint::family::ipv4)
    {
        return 0;
    }
    return load_be32(e.address.data());
}

} // namespace

nanoseconds system_process::root_distance(const clock_filter& f, const peer_variables& v,
                                          monotonic_time now) noexcept
{
    const filter_output& o = f.output();
    nanoseconds total = core::saturating_add(v.root_delay, o.delay);
    if (total < k_min_dispersion)
    {
        total = k_min_dispersion;
    }
    nanoseconds d = half(total);
    d = core::saturating_add(d, v.root_dispersion);
    d = core::saturating_add(d, f.dispersion_at(now));
    return core::saturating_add(d, o.jitter);
}

bool system_process::update(const inputs& in, monotonic_time now,
                            const ntp_client_options& options,
                            sync::time_observation& out) noexcept
{
    size_t m = 0;
    for (size_t i = 0; i < in.peers.size() && m < in.candidates.size(); ++i)
    {
        const clock_filter& f = in.filters[i];
        const peer_variables& v = in.vars[i];
        const peer& p = in.peers[i];
        if (!f.output().valid || v.leap == leap_indicator::unknown ||
            v.stratum >= k_max_stratum || p.reach() == 0U || p.state() != peer_state::active)
        {
            continue;
        }
        if (options.local_reference_id != 0U && v.reference_id == options.local_reference_id)
        {
            continue; // timing loop
        }
        const nanoseconds lambda = root_distance(f, v, now);
        if (lambda > core::saturating_add(k_max_distance,
                                          phi_growth(log2_to_ns(p.poll_exponent()))))
        {
            continue;
        }
        in.candidates[m++] = candidate{i, f.output().offset, f.output().jitter, lambda, v.stratum};
    }

    const size_t previous = m_vars.synchronised ? m_vars.system_association : SIZE_MAX;
    const selection_result sel =
        select_combine(in.candidates.first(m), in.edges, options.selection, previous);
    m_vars.synchronised = sel.synchronised;
    if (!sel.synchronised)
    {
        m_vars.survivors = 0;
        return false;
    }
    const size_t sp = sel.system_association;
    const filter_output& po = in.filters[sp].output();
    m_vars.survivors = sel.survivors;
    if (m_vars.ever_synchronised && po.t <= m_vars.update_time)
    {
        return false; // never use an old sample or the same sample twice
    }

    const peer_variables& pv = in.vars[sp];
    trust_level trust = trust_level::local_authority;
    for (size_t i = 0; i < sel.survivors; ++i)
    {
        trust = weaker(trust, in.vars[in.candidates[i].association].trust);
    }

    m_vars.ever_synchronised = true;
    m_vars.system_association = sp;
    m_vars.leap = pv.leap;
    m_vars.stratum = static_cast<uint8_t>(pv.stratum + 1U);
    m_vars.offset = sel.offset;
    m_vars.jitter = sel.jitter;
    m_vars.root_delay = core::saturating_add(pv.root_delay, po.delay);
    // A.5.5.4 without the |THETA| term: the local clock's own error is the discipline's to
    // report (clock_quality), not the client's.
    nanoseconds increment = core::saturating_add(in.filters[sp].dispersion_at(now), sel.jitter);
    if (increment < k_min_dispersion)
    {
        increment = k_min_dispersion;
    }
    m_vars.root_dispersion = core::saturating_add(pv.root_dispersion, increment);
    m_vars.reference_id = ipv4_refid(in.peers[sp].config().address);
    m_vars.update_time = po.t;
    m_vars.trust = trust;

    out = sync::time_observation{};
    out.source = options.system_id;
    out.kind = sync::reference_kind::ntp;
    out.trust = trust;
    out.local = po.t;
    out.reference = realtime_time{po.t.time_since_epoch() + sel.offset};
    out.delay = po.delay;
    out.uncertainty = core::saturating_add(
        core::saturating_add(half(po.delay), in.filters[sp].dispersion_at(now)), sel.jitter);
    out.root_error = core::saturating_add(half(pv.root_delay), pv.root_dispersion);
    out.stratum = pv.stratum;
    out.leap = pv.leap;
    return true;
}

bool ntp_process_sample(system_process& sys, const system_process::inputs& in, size_t index,
                        const peer_result& r, nanoseconds precision,
                        const ntp_client_options& options, monotonic_time now,
                        sync::time_observation& out) noexcept
{
    const sample& s = r.measurement;
    peer_variables& v = in.vars[index];
    v.leap = s.leap;
    v.stratum = s.stratum;
    v.root_delay = s.root_delay;
    v.root_dispersion = s.root_dispersion;
    v.reference_id = s.reference_id;
    v.trust = r.trust;
    const bool published =
        in.filters[index].add(s.monotonic_offset(), s.delay, s.dispersion, s.local, precision,
                              log2_to_ns(in.peers[index].poll_exponent()),
                              sys.variables().ever_synchronised);
    if (!published)
    {
        return false;
    }
    return sys.update(in, now, options, out);
}

} // namespace chronos::ntp
