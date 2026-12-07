// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/on_wire.hpp"

#include "chronos/core/arithmetic.hpp"

namespace chronos::ntp
{

result<sample> compute_sample(const header& r, const exchange& x, response_status& why) noexcept
{
    // Test 6: server synchronised with a valid stratum.
    if (r.leap == leap_indicator::unknown || r.stratum >= k_max_stratum || r.stratum == 0U)
    {
        why = response_status::unsynchronised;
        return errc::rejected;
    }
    // Test 7: root distance below MAXDISP (erratum 5978) and reference time not after transmit.
    const nanoseconds root_delay = r.root_delay.to_ns();
    const nanoseconds root_disp = r.root_dispersion.to_ns();
    if (root_delay / 2 + root_disp >= k_max_dispersion ||
        difference(r.reference, r.transmit).count() > 0)
    {
        why = response_status::bad_header;
        return errc::rejected;
    }
    if (r.receive.is_zero() || r.transmit.is_zero())
    {
        why = response_status::bad_timestamps;
        return errc::rejected;
    }
    const nanoseconds local_rtt = x.t4 - x.t1;
    const nanoseconds server_hold = difference(r.transmit, r.receive);
    // A server cannot hold a request much longer than the local round trip; beyond MAXDISP of
    // slack the timestamps are bogus. The round trip itself is bounded by the poll lifetime.
    if (local_rtt.count() < 0 || server_hold.count() < 0 ||
        local_rtt > nanoseconds{int64_t{1} << 49} || server_hold > local_rtt + k_max_dispersion)
    {
        why = response_status::bad_timestamps;
        return errc::rejected;
    }
    const result<realtime_time> t2 = to_realtime(r.receive, x.pivot);
    if (!t2)
    {
        why = response_status::bad_timestamps;
        return errc::rejected;
    }

    sample s;
    s.local = x.t1 + local_rtt / 2;
    s.reference = t2.value() + server_hold / 2;
    const nanoseconds precision = log2_to_ns(x.local_precision);
    nanoseconds delay = local_rtt - server_hold;
    if (delay < precision)
    {
        delay = precision; // RFC 5905 §8: clamp, a negative delay is a rate artefact.
    }
    s.delay = delay;
    s.dispersion = core::saturating_add(core::saturating_add(log2_to_ns(r.precision), precision),
                                        phi_growth(local_rtt));
    s.root_delay = root_delay;
    s.root_dispersion = root_disp;
    s.reference_id = r.reference_id;
    s.server_transmit = r.transmit;
    s.leap = r.leap;
    s.stratum = r.stratum;
    s.server_precision = r.precision;
    s.server_poll = r.poll;
    why = response_status::accepted;
    return s;
}

} // namespace chronos::ntp
