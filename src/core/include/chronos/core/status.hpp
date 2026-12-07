// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file status.hpp
/// @brief Synchronisation state, trust and quality vocabulary shared by all modules.
///
/// Accuracy (closeness to true time), precision (resolution/repeatability), synchronisation
/// state (whether a reference is being tracked) and trust (whether the reference is believed
/// genuine) are separate properties and are reported separately.

#pragma once

#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos
{

/// @brief Synchronisation state of a clock that can be steered by external references.
enum class sync_state : uint8_t
{
    uninitialised,  ///< No time established at all.
    unsynchronised, ///< Running from a local estimate (e.g. RTC) with no reference lock.
    acquiring,      ///< Reference(s) present; estimating offset/frequency.
    synchronised,   ///< Locked to a reference within the configured error bound.
    holdover,       ///< Reference lost; free-running on the last frequency estimate.
    degraded,       ///< Synchronised but error bound exceeds the configured target.
    faulted,        ///< Inconsistent references or internal fault; output untrustworthy.
};

/// @brief How much a reference (and the time derived from it) is believed to be genuine.
enum class trust_level : uint8_t
{
    untrusted,       ///< Unverified or known-suspect input.
    unauthenticated, ///< Plausible input from an unauthenticated source.
    authenticated,   ///< Cryptographically authenticated reference.
    local_authority, ///< Locally attached reference (GNSS/PPS, operator, RTC) trusted by policy.
};

/// @brief Leap second announcement state (UTC).
enum class leap_indicator : uint8_t
{
    none = 0,
    insert = 1,  ///< Last minute of the current UTC day has 61 seconds.
    remove = 2,  ///< Last minute of the current UTC day has 59 seconds.
    unknown = 3, ///< Not known (e.g. NTP alarm condition).
};

/// @brief Quality summary of a disciplined clock.
struct clock_quality
{
    sync_state state{sync_state::uninitialised};
    trust_level trust{trust_level::untrusted};
    leap_indicator leap{leap_indicator::unknown};
    /// Distance from a primary reference of the selected (or last holdover) source.
    /// 0..15 while locked/holdover/acquiring; 16 when unsynchronised, uninitialised or faulted.
    uint8_t stratum{16};
    nanoseconds max_error{nanoseconds::max()}; ///< Upper bound on |clock - reference time|.
    nanoseconds est_error{nanoseconds::max()}; ///< Estimated (1-sigma-like) error.
    bool tai_offset_valid{false};              ///< UTC-TAI offset known from a reference/table.
    int16_t tai_offset_s{0};                   ///< TAI - UTC in seconds when valid.
};

} // namespace chronos
