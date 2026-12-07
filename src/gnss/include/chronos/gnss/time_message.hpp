// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file time_message.hpp
/// @brief Receiver-independent "this is the time of epoch X" message, as produced from NMEA
///        sentences (nmea_time_source) or by an integrator decoding a binary receiver protocol.

#pragma once

#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::gnss
{

/// @brief Whether the receiver says its time solution is valid.
enum class fix_validity : uint8_t
{
    unknown, ///< The message carries no validity and none could be correlated.
    invalid, ///< Receiver reports no fix / data not valid.
    valid,   ///< Receiver reports a valid fix.
};

enum class message_origin : uint8_t
{
    nmea_rmc,
    nmea_zda,
    binary, ///< Integrator-decoded receiver message (e.g. a vendor timing message).
};

/// @brief Absolute time label for one receiver epoch.
struct time_message
{
    /// Local monotonic instant at which the message started to arrive.
    monotonic_time received{};
    /// POSIX UTC of the labelled epoch. For a leap-second label (23:59:60) this is the POSIX
    /// time of 23:59:59 and @ref leap_second_label is set.
    realtime_time utc{};
    bool leap_second_label{false};
    fix_validity validity{fix_validity::unknown};
    /// Leap second announced for the end of the current UTC day, if the receiver reports it.
    leap_indicator leap{leap_indicator::unknown};
    /// GPS - UTC in seconds when the receiver reports it (TAI - UTC = this + 19).
    bool gps_utc_valid{false};
    int16_t gps_minus_utc_s{0};
    message_origin origin{message_origin::binary};
};

} // namespace chronos::gnss
