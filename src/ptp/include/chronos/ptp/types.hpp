// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file types.hpp
/// @brief PTP vocabulary types: identities, timestamps, scaled time intervals, clock quality,
///        message types, flag bits and well-known addresses.
///
/// Provenance. IEEE 1588-2019 is not available to this project. Every definition here is
/// derived from public sources and is NOT verified against the IEEE 1588 text:
/// * [LPTP] linuxptp, git 227bbd4715bf4cb735be4947e987032f41457585 (version.sh 4.4, 2026-08-09):
///   msg.h, ddt.h, ds.h, fsm.h, config.c, udp.c (read only, GPL-2.0; behaviour reference only).
/// * [WS] Wireshark epan/dissectors/packet-ptp.c (master, fetched 2026-12-07, sha256
///   b156146455c7864987660991526ec5d6b65aeb83f4a625997b4c27e5f9c94fd1; GPL, format reference
///   only).
/// * [CAP] packets emitted by linuxptp ptp4l 4.0 captured on a veth pair (see
///   src/ptp/tests/vectors/README.md).

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <cstring>

namespace chronos::ptp
{

// ── well-known transport parameters ([LPTP] udp.c, config.c) ──

inline constexpr uint16_t k_event_udp_port = 319;   ///< Event messages (Sync, Delay_Req, Pdelay_*).
inline constexpr uint16_t k_general_udp_port = 320; ///< General messages.
inline constexpr uint16_t k_ethertype = 0x88F7;     ///< Raw Ethernet transport.
inline constexpr std::array<uint8_t, 4> k_primary_ipv4{224, 0, 1, 129};
inline constexpr std::array<uint8_t, 4> k_pdelay_ipv4{224, 0, 0, 107};
inline constexpr std::array<uint8_t, 6> k_primary_mac{0x01, 0x1B, 0x19, 0x00, 0x00, 0x00};
inline constexpr std::array<uint8_t, 6> k_pdelay_mac{0x01, 0x80, 0xC2, 0x00, 0x00, 0x0E};

// ── message types ([LPTP] msg.h, [WS]) ─────────────────────────

enum class message_type : uint8_t
{
    sync = 0x0,
    delay_req = 0x1,
    pdelay_req = 0x2,
    pdelay_resp = 0x3,
    follow_up = 0x8,
    delay_resp = 0x9,
    pdelay_resp_follow_up = 0xA,
    announce = 0xB,
    signaling = 0xC,
    management = 0xD,
};

/// @brief True for message types carried on the event channel (timestamped on tx and rx).
[[nodiscard]] constexpr bool is_event(message_type t) noexcept
{
    return static_cast<uint8_t>(t) < 0x8U;
}

/// @brief True when @p raw (low nibble of octet 0) names a message type this module knows.
[[nodiscard]] constexpr bool is_known_message_type(uint8_t raw) noexcept
{
    return raw <= 0x3U || (raw >= 0x8U && raw <= 0xDU);
}

// ── flag bits, as a 16-bit value: flagField[0] << 8 | flagField[1] ([LPTP] msg.h, [WS]) ──

namespace flag
{
inline constexpr uint16_t alternate_master = 0x0100;
inline constexpr uint16_t two_step = 0x0200;
inline constexpr uint16_t unicast = 0x0400;
inline constexpr uint16_t leap61 = 0x0001;
inline constexpr uint16_t leap59 = 0x0002;
inline constexpr uint16_t utc_offset_valid = 0x0004;
inline constexpr uint16_t ptp_timescale = 0x0008;
inline constexpr uint16_t time_traceable = 0x0010;
inline constexpr uint16_t frequency_traceable = 0x0020;
inline constexpr uint16_t synchronization_uncertain = 0x0040;
} // namespace flag

/// @brief logMessageInterval value used where no interval applies ([LPTP] port.c, [CAP]).
inline constexpr int8_t k_log_interval_unspecified = 0x7F;

// ── identities ([LPTP] ddt.h, bmc.c) ───────────────────────────

/// @brief 8-octet clock identity. Ordering is byte-wise (as memcmp in [LPTP] bmc.c).
struct clock_identity
{
    std::array<uint8_t, 8> bytes{};

    [[nodiscard]] constexpr bool operator==(const clock_identity&) const noexcept = default;
    [[nodiscard]] constexpr std::strong_ordering operator<=>(const clock_identity& o) const noexcept
    {
        for (size_t i = 0; i < bytes.size(); ++i)
        {
            if (bytes[i] != o.bytes[i])
            {
                return bytes[i] < o.bytes[i] ? std::strong_ordering::less
                                             : std::strong_ordering::greater;
            }
        }
        return std::strong_ordering::equal;
    }

    /// @brief EUI-48 to EUI-64 style identity (MAC[0..2] FF FE MAC[3..5]) as linuxptp builds
    ///        it from an interface address ([CAP]: 968cd6.fffe.d0b788).
    [[nodiscard]] static constexpr clock_identity from_mac(const std::array<uint8_t, 6>& mac) noexcept
    {
        return clock_identity{{mac[0], mac[1], mac[2], 0xFF, 0xFE, mac[3], mac[4], mac[5]}};
    }
};

/// @brief Clock identity plus port number. Ordering: identity, then port number ([LPTP] bmc.c
///        portid_cmp).
struct port_identity
{
    clock_identity clock{};
    uint16_t port_number{0};

    [[nodiscard]] constexpr bool operator==(const port_identity&) const noexcept = default;
    [[nodiscard]] constexpr std::strong_ordering operator<=>(const port_identity&) const noexcept = default;
};

/// @brief Clock quality triple advertised in Announce ([LPTP] ddt.h ClockQuality).
///
/// Named clock_quality_fields to keep it distinct from chronos::clock_quality (the local
/// clock's sync state, trust and error bounds).
struct clock_quality_fields
{
    uint8_t clock_class{248};
    uint8_t clock_accuracy{0xFE};
    uint16_t offset_scaled_log_variance{0xFFFF};

    [[nodiscard]] constexpr bool operator==(const clock_quality_fields&) const noexcept = default;
};

/// @brief Clock class used by slave-only clocks ([LPTP] clock.c sets 255 for slaveOnly).
inline constexpr uint8_t k_clock_class_slave_only = 255;
/// @brief linuxptp default for clockClass and clock_class_threshold ([LPTP] ds.h).
inline constexpr uint8_t k_clock_class_default = 248;
/// @brief clockAccuracy "unknown" ([WS] ptp_v2_clockAccuracy_vals).
inline constexpr uint8_t k_clock_accuracy_unknown = 0xFE;
/// @brief timeSource INTERNAL_OSCILLATOR ([LPTP] ds.h, [WS]).
inline constexpr uint8_t k_time_source_internal_oscillator = 0xA0;

/// @brief Accuracy bound for a clockAccuracy enumeration value, from the descriptions in
///        [WS] ptp_v2_clockAccuracy_vals (0x17 = 1 ps ... 0x30 = 10 s).
/// @return errc::not_found for 0x31 (">10 s"), 0xFE (unknown), reserved and profile values.
///         Values below 1 ns round up to 1 ns.
[[nodiscard]] constexpr result<nanoseconds> accuracy_bound(uint8_t clock_accuracy) noexcept
{
    constexpr int64_t k_table[] = {
        1, 1, 1, 1, 1, 1, 1,                    // 0x17..0x1D: 1 ps .. 1 ns
        3, 10, 25, 100, 250,                    // 0x1E..0x22: 2.5 ns .. 250 ns
        1'000, 2'500, 10'000, 25'000, 100'000, 250'000,
        1'000'000, 2'500'000, 10'000'000, 25'000'000, 100'000'000, 250'000'000,
        1'000'000'000, 10'000'000'000,           // 0x2F, 0x30
    };
    if (clock_accuracy < 0x17U || clock_accuracy > 0x30U)
    {
        return errc::not_found;
    }
    return nanoseconds{k_table[clock_accuracy - 0x17U]};
}

/// @brief Smallest clockAccuracy enumeration whose bound covers @p bound (0xFE when none does).
[[nodiscard]] constexpr uint8_t accuracy_for_bound(nanoseconds bound) noexcept
{
    if (bound.count() < 0)
    {
        return k_clock_accuracy_unknown;
    }
    for (uint8_t v = 0x1DU; v <= 0x30U; ++v)
    {
        const auto b = accuracy_bound(v);
        if (b.has_value() && bound <= b.value())
        {
            return v;
        }
    }
    return k_clock_accuracy_unknown;
}

// ── timestamps and intervals ───────────────────────────────────

inline constexpr uint64_t k_max_ptp_seconds = (uint64_t{1} << 48) - 1U;

/// @brief On-wire 80-bit timestamp: 48-bit seconds and 32-bit nanoseconds ([LPTP] ddt.h).
struct ptp_timestamp
{
    uint64_t seconds{0}; ///< 0 .. 2^48-1.
    uint32_t nanoseconds{0};

    [[nodiscard]] constexpr bool operator==(const ptp_timestamp&) const noexcept = default;

    /// @brief Seconds fit in 48 bits and nanoseconds < 1e9. The nanosecond check is a
    ///        Chronos decision (linuxptp does not check it); invalid values are rejected.
    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return seconds <= k_max_ptp_seconds && nanoseconds < 1'000'000'000U;
    }

    /// @brief Nanoseconds since the PTP epoch (fits int64 until about 2262).
    /// @return errc::out_of_range when invalid or not representable.
    [[nodiscard]] constexpr result<chronos::nanoseconds> to_ns() const noexcept
    {
        constexpr uint64_t k_max_s = static_cast<uint64_t>(INT64_MAX / 1'000'000'000) - 1U;
        if (!valid() || seconds > k_max_s)
        {
            return errc::out_of_range;
        }
        return chronos::nanoseconds{static_cast<int64_t>(seconds) * 1'000'000'000 +
                                    static_cast<int64_t>(nanoseconds)};
    }

    /// @return errc::out_of_range for negative input.
    [[nodiscard]] static constexpr result<ptp_timestamp> from_ns(chronos::nanoseconds ns) noexcept
    {
        if (ns.count() < 0)
        {
            return errc::out_of_range;
        }
        return ptp_timestamp{static_cast<uint64_t>(ns.count() / 1'000'000'000),
                             static_cast<uint32_t>(ns.count() % 1'000'000'000)};
    }
};

/// @brief TimeInterval / correctionField: signed nanoseconds scaled by 2^16 ([LPTP] ddt.h).
struct time_interval
{
    /// Value [WS] identifies as the "too big" distinguished value; samples carrying it are
    /// rejected (Chronos decision).
    static constexpr int64_t k_too_big = INT64_MAX;

    int64_t scaled_ns{0};

    [[nodiscard]] constexpr bool operator==(const time_interval&) const noexcept = default;

    [[nodiscard]] static constexpr time_interval from_ns(chronos::nanoseconds ns) noexcept
    {
        constexpr int64_t k_lim = INT64_MAX >> 16;
        const int64_t v = ns.count();
        if (v >= k_lim)
        {
            return time_interval{k_too_big};
        }
        if (v <= -k_lim)
        {
            return time_interval{-k_lim * 65536};
        }
        return time_interval{v * 65536};
    }

    /// @brief Round to the nearest nanosecond (half away from zero).
    [[nodiscard]] constexpr chronos::nanoseconds to_ns() const noexcept
    {
        const int64_t q = scaled_ns / 65536;
        const int64_t r = scaled_ns % 65536;
        if (r >= 32768)
        {
            return chronos::nanoseconds{q + 1};
        }
        if (r <= -32768)
        {
            return chronos::nanoseconds{q - 1};
        }
        return chronos::nanoseconds{q};
    }
};

// ── port states and data sets ([LPTP] fsm.h, ds.h) ─────────────

/// @brief Port states, numbered as in [LPTP] fsm.h. grand_master is a linuxptp extension that
///        marks a master port whose clock is the grandmaster.
enum class port_state : uint8_t
{
    initializing = 1,
    faulty,
    disabled,
    listening,
    pre_master,
    master,
    passive,
    uncalibrated,
    slave,
    grand_master,
};

enum class delay_mechanism : uint8_t
{
    e2e,  ///< Delay_Req / Delay_Resp.
    p2p,  ///< Pdelay_Req / Pdelay_Resp / Pdelay_Resp_Follow_Up.
};

} // namespace chronos::ptp
