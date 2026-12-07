// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file sync_adapter.hpp
/// @brief Report an RTC-based boot estimate as a sync::time_observation.
///
/// Available only when chronos::sync is part of the build (chronos::rtc itself does not depend
/// on it); otherwise this header declares nothing. Link chronos::sync to use it.
///
/// The observation is marked reference_kind::rtc, trust_level::untrusted and stratum 16 (an
/// RTC is not synchronised to anything by itself), so reference selection can use it as a
/// last-resort, wide-uncertainty input but never as a synchronisation source.

#pragma once

#if __has_include("chronos/sync/observation.hpp")

#include "chronos/rtc/boot.hpp"
#include "chronos/sync/observation.hpp"

namespace chronos::rtc
{

[[nodiscard]] constexpr sync::time_observation to_observation(const boot_estimate& estimate,
                                                              sync::reference_id source) noexcept
{
    sync::time_observation obs{};
    obs.source = source;
    obs.kind = estimate.source == boot_source::rtc ? sync::reference_kind::rtc
                                                   : sync::reference_kind::persistent;
    obs.trust = trust_level::untrusted;
    obs.local = estimate.at;
    obs.reference = estimate.time;
    obs.uncertainty = estimate.uncertainty;
    obs.delay = nanoseconds{0};
    obs.root_error = nanoseconds{0};
    obs.stratum = 16;
    obs.leap = leap_indicator::unknown;
    obs.tai_offset_valid = false;
    return obs;
}

} // namespace chronos::rtc

#endif
