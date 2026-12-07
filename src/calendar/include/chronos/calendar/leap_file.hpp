// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file leap_file.hpp
/// @brief Bounded, allocation-free parser for the IANA/IERS `leap-seconds.list` format.
///
/// Format as distributed at https://data.iana.org/time-zones/tzdb/leap-seconds.list and
/// https://hpiers.obspm.fr/iers/bul/bulc/ntp/leap-seconds.list (behaviour checked against the
/// file updated through IERS Bulletin C 72, July 2026, and the hash procedure described by the
/// IERS `ntp/sources/README` and implemented in ntpd's leapsec.c):
/// * `#$ <ntp seconds>`  last update; `#@ <ntp seconds>` expiry; `#h <5 hex words>` SHA-1;
/// * data lines `<ntp seconds> <TAI-UTC> [# comment]`; every other `#` line is a comment.
/// * The hash covers the digits of the `#$` and `#@` values and of the data fields (all
///   whitespace and comments excluded), in file order.
/// NTP seconds count from 1900-01-01 (era 0); POSIX = NTP - 2208988800.
///
/// The parser reads only inside @p text, never writes outside @p storage, and runs in time
/// linear in the input. Strict: unknown `#` directives are comments, but a duplicated
/// directive, a malformed number or an inconsistent table is errc::malformed.

#pragma once

#include "chronos/calendar/leap_table.hpp"
#include "chronos/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::calendar
{

/// @brief What to do with the `#h` integrity hash.
enum class leap_hash_policy : uint8_t
{
    require,           ///< Missing or mismatching hash -> errc::rejected (default).
    verify_if_present, ///< Mismatch -> errc::rejected; absence accepted.
    ignore,            ///< Do not compute (the hash line must still be well-formed).
};

struct leap_file
{
    leap_table table{}; ///< Views the caller's storage.
    bool hash_present{false};
    bool hash_verified{false};
};

/// @brief Parse a leap-seconds.list file into caller-provided @p storage.
/// @return errc::malformed for syntax/consistency errors, errc::no_resources when @p storage
///         is too small, errc::rejected for a hash failure under the chosen policy.
[[nodiscard]] result<leap_file>
parse_leap_seconds_list(std::span<const char> text, std::span<leap_entry> storage,
                        leap_hash_policy policy = leap_hash_policy::require) noexcept;

} // namespace chronos::calendar
