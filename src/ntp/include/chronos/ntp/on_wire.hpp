// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file on_wire.hpp
/// @brief Client/server on-wire computation (RFC 5905 §8, §9.2) in integer nanoseconds.
///
/// Chronos keeps the client's own timestamps (T1 transmit, T4 receive) in the local monotonic
/// domain and never puts them on the wire. The server timestamps T2/T3 are mapped to realtime
/// with an explicit era pivot. A sample therefore states "the server's UTC at local monotonic
/// instant m was r", with
///   m = T1 + (T4 - T1) / 2,   r = T2 + (T3 - T2) / 2,
///   delay = (T4 - T1) - (T3 - T2)  (clamped to at least the local precision),
/// which is the RFC 5905 §8 offset/delay pair expressed against the monotonic timeline: the
/// classic offset is theta = r - realtime(m). Because only first-order differences of NTP
/// timestamps are used (T3 - T2) and the client side never uses NTP-format time, the 34/68-year
/// ambiguity limits of §8 do not apply to the client clock: an unset local realtime clock still
/// yields correct samples.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"
#include "chronos/ntp/packet.hpp"
#include "chronos/ntp/timestamp.hpp"

#include <cstdint>

namespace chronos::ntp
{

// ── RFC 5905 §7.2 and appendix A.1.1 parameters ──────────────────

inline constexpr nanoseconds k_max_dispersion{16'000'000'000};  ///< MAXDISP 16 s.
inline constexpr nanoseconds k_min_dispersion{5'000'000};       ///< MINDISP 0.005 s (§7.2).
inline constexpr nanoseconds k_max_distance{1'000'000'000};     ///< MAXDIST 1 s.
inline constexpr int64_t k_phi_ppb = 15'000;                     ///< PHI 15e-6 s/s.
inline constexpr nanoseconds k_burst_interval{2'000'000'000};   ///< BTIME 2 s (A.5.7).
inline constexpr uint8_t k_burst_count = 8;                      ///< BCOUNT (§13.1).
inline constexpr uint8_t k_unreach_limit = 24;                   ///< UNREACH (§13.1).
inline constexpr int8_t k_max_rate_poll = 13;                    ///< RFC 8633 §5.4 RATE ceiling.

/// @brief Dispersion growth PHI * @p dt, rounded up; negative @p dt gives zero.
[[nodiscard]] constexpr nanoseconds phi_growth(nanoseconds dt) noexcept
{
    if (dt.count() <= 0)
    {
        return nanoseconds{0};
    }
    // dt <= ~292 years so dt / 1e9 * 15000 cannot overflow; keep the remainder for precision.
    const int64_t s = dt.count() / 1'000'000'000;
    const int64_t r = dt.count() % 1'000'000'000;
    return nanoseconds{s * k_phi_ppb + (r * k_phi_ppb + 999'999'999) / 1'000'000'000};
}

/// @brief One measurement against a server.
struct sample
{
    monotonic_time local{};       ///< Local midpoint of the exchange.
    realtime_time reference{};    ///< Server UTC at @ref local.
    nanoseconds delay{0};         ///< Round-trip delay, >= local precision.
    nanoseconds dispersion{0};    ///< epsilon_0 = rho_server + rho_local + PHI * (T4 - T1).
    nanoseconds root_delay{0};    ///< Server's root delay.
    nanoseconds root_dispersion{0};
    uint32_t reference_id{0};
    timestamp64 server_transmit{};
    leap_indicator leap{leap_indicator::unknown};
    uint8_t stratum{k_max_stratum};
    int8_t server_precision{0};
    int8_t server_poll{0};

    /// @brief Reference minus local monotonic (the offset against the monotonic timeline).
    [[nodiscard]] constexpr nanoseconds monotonic_offset() const noexcept
    {
        return reference.time_since_epoch() - local.time_since_epoch();
    }
};

/// @brief Reasons a server response is not used. Shared by the clients' diagnostics.
enum class response_status : uint8_t
{
    accepted,
    malformed,          ///< Structural decode failure.
    not_server_mode,    ///< Mode is not 4.
    bad_version,        ///< Version not 1..4.
    wrong_source,       ///< Not from the configured server address/port.
    unsolicited,        ///< No request outstanding (late, duplicate or replayed).
    bogus_origin,       ///< Origin timestamp does not match the request (RFC 5905 §8 test 2).
    zero_transmit,      ///< Transmit timestamp zero.
    duplicate,          ///< Transmit timestamp equals the previous accepted one (test 1).
    auth_failed,        ///< Required MAC/NTS verification failed (test 5).
    kiss_of_death,      ///< KoD handled (DENY/RSTR/RATE/NTSN) or ignored.
    unsynchronised,     ///< Server LI=3 or stratum >= 16 (test 6).
    bad_header,         ///< Root distance >= MAXDISP or reference time after transmit (test 7).
    bad_timestamps,     ///< T2/T3 inconsistent, T4 < T1 or unrepresentable.
};

/// @brief Inputs of one exchange.
struct exchange
{
    monotonic_time t1{}; ///< Local transmit instant (monotonic).
    monotonic_time t4{}; ///< Local receive instant (monotonic).
    int8_t local_precision{-20};
    era_pivot pivot{k_default_era_pivot};
};

/// @brief RFC 5905 A.5.1.1 packet() checks and the §8 computation for a validated response
///        (origin, duplicate and authentication checks are the caller's).
/// @return The sample, or the response_status explaining the rejection (as errc::rejected with
///         @p why set).
[[nodiscard]] result<sample> compute_sample(const header& response, const exchange& x,
                                            response_status& why) noexcept;

} // namespace chronos::ntp
