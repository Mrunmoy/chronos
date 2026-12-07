// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/sntp_client.hpp"

#include "chronos/core/arithmetic.hpp"

namespace chronos::ntp
{

sync::time_observation make_observation(sync::reference_id id, sync::reference_kind kind,
                                        const peer_result& r) noexcept
{
    const sample& s = r.measurement;
    sync::time_observation obs;
    obs.source = id;
    obs.kind = kind;
    obs.trust = r.trust;
    obs.local = s.local;
    obs.reference = s.reference;
    obs.delay = s.delay;
    obs.uncertainty = core::saturating_add(nanoseconds{s.delay.count() / 2}, s.dispersion);
    obs.root_error = core::saturating_add(nanoseconds{s.root_delay.count() / 2}, s.root_dispersion);
    obs.stratum = s.stratum;
    obs.leap = s.leap;
    return obs;
}

} // namespace chronos::ntp
