// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file message.hpp
/// @brief Bounds-checked PTP version 2 message encode/decode (no allocation, no copies of TLVs).
///
/// Layouts are derived from linuxptp msg.h/ddt.h and cross-checked against the field offsets in
/// Wireshark packet-ptp.c and against packets captured from ptp4l (see types.hpp for exact
/// revisions). Derived from those sources, not verified against IEEE 1588 text.
///
/// | Message                | Body after the 34-octet header                         | Total |
/// |------------------------|--------------------------------------------------------|-------|
/// | Sync, Delay_Req, Follow_Up | timestamp (10)                                     | 44    |
/// | Delay_Resp             | receiveTimestamp (10), requestingPortIdentity (10)     | 54    |
/// | Pdelay_Req             | originTimestamp (10), reserved (10)                    | 54    |
/// | Pdelay_Resp, Pdelay_Resp_Follow_Up | timestamp (10), requestingPortIdentity (10) | 54    |
/// | Announce               | originTimestamp, currentUtcOffset, reserved, priority1, quality, priority2, grandmasterIdentity, stepsRemoved, timeSource | 64 |
/// | Signaling              | targetPortIdentity (10)                                | 44    |
/// | Management             | targetPortIdentity, startingBoundaryHops, boundaryHops, action, reserved | 48 |
///
/// Decode rules (linuxptp msg.c msg_post_recv / suffix_post_recv unless noted):
/// * fewer than 34 octets: errc::malformed;
/// * major version (low nibble of octet 1) other than 2: errc::not_supported (linuxptp ignores);
/// * unknown messageType: errc::malformed;
/// * messageLength shorter than the fixed body, or longer than the datagram: errc::malformed;
/// * octets beyond messageLength are ignored (Chronos decision: link-layer padding of short
///   Ethernet frames; linuxptp would parse them as TLVs);
/// * the suffix (messageLength minus fixed body) must be an exact sequence of TLVs, each a
///   4-octet type/length header with an even length that fits: errc::malformed otherwise;
/// * timestamps with nanoseconds >= 1e9 are rejected as errc::malformed (Chronos decision).

#pragma once

#include "chronos/ptp/types.hpp"

#include "chronos/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::ptp
{

inline constexpr size_t k_header_size = 34;
inline constexpr uint8_t k_version_major = 2;
/// minorVersionPTP transmitted (linuxptp PTP_MINOR_VERSION; [CAP] octet 1 = 0x12).
inline constexpr uint8_t k_version_minor = 1;
/// Largest message this module encodes (Announce) without TLVs.
inline constexpr size_t k_max_fixed_message_size = 64;

/// @brief Fixed body length of a message type (header included).
[[nodiscard]] constexpr size_t fixed_length(message_type t) noexcept
{
    switch (t)
    {
    case message_type::sync:
    case message_type::delay_req:
    case message_type::follow_up:
    case message_type::signaling: return 44;
    case message_type::delay_resp:
    case message_type::pdelay_req:
    case message_type::pdelay_resp:
    case message_type::pdelay_resp_follow_up: return 54;
    case message_type::announce: return 64;
    case message_type::management: return 48;
    }
    return 0;
}

/// @brief Legacy controlField value per message type ([WS] ptp_controlfield_vals). linuxptp
///        transmits 0 and ignores it on receipt ([CAP]); Chronos transmits these values and
///        ignores the field on receipt.
[[nodiscard]] constexpr uint8_t control_field(message_type t) noexcept
{
    switch (t)
    {
    case message_type::sync: return 0;
    case message_type::delay_req: return 1;
    case message_type::follow_up: return 2;
    case message_type::delay_resp: return 3;
    case message_type::management: return 4;
    default: return 5;
    }
}

/// @brief Common message header.
struct header
{
    uint8_t transport_specific{0}; ///< majorSdoId nibble (0..15); 1 is used by 802.1AS.
    message_type type{message_type::sync};
    uint8_t version{k_version_major};
    uint8_t minor_version{k_version_minor};
    uint16_t message_length{0}; ///< Filled in by encode().
    uint8_t domain{0};
    uint8_t minor_sdo_id{0};
    uint16_t flags{0}; ///< flagField[0] << 8 | flagField[1]; see namespace flag.
    time_interval correction{};
    uint32_t message_type_specific{0};
    port_identity source{};
    uint16_t sequence_id{0};
    uint8_t control{0};
    int8_t log_message_interval{0};

    [[nodiscard]] constexpr bool has(uint16_t f) const noexcept
    {
        return (flags & f) == f;
    }
};

/// @brief Announce body fields.
struct announce_body
{
    int16_t current_utc_offset{0};
    uint8_t grandmaster_priority1{128};
    clock_quality_fields grandmaster_quality{};
    uint8_t grandmaster_priority2{128};
    clock_identity grandmaster_identity{};
    uint16_t steps_removed{0};
    uint8_t time_source{k_time_source_internal_oscillator};

    [[nodiscard]] constexpr bool operator==(const announce_body&) const noexcept = default;
};

/// @brief Management body fields (the TLV that follows is left undecoded in @ref message::tlvs).
struct management_body
{
    uint8_t starting_boundary_hops{0};
    uint8_t boundary_hops{0};
    uint8_t action{0}; ///< Low nibble of octet 46.
};

/// @brief Decoded message. Which members are meaningful depends on @ref header::type:
/// * @ref timestamp: origin (Sync, Delay_Req, Pdelay_Req, Announce), preciseOrigin (Follow_Up),
///   receive (Delay_Resp), requestReceipt (Pdelay_Resp), responseOrigin (Pdelay_Resp_Follow_Up);
/// * @ref port: requesting port (Delay_Resp, Pdelay_Resp, Pdelay_Resp_Follow_Up) or target port
///   (Signaling, Management);
/// * @ref announce, @ref management: those message types only.
/// @ref tlvs views the decode input buffer and is valid only as long as that buffer.
struct message
{
    header hdr{};
    ptp_timestamp timestamp{};
    port_identity port{};
    announce_body announce{};
    management_body management{};
    std::span<const uint8_t> tlvs{};
};

/// @brief Decode @p data into @p out. On error @p out is unspecified.
/// @return errc::ok, errc::malformed or errc::not_supported (see file comment).
[[nodiscard]] errc decode(std::span<const uint8_t> data, message& out) noexcept;

/// @brief Encode @p msg into @p out; messageLength is computed from the type and @p msg.tlvs,
///        which are copied verbatim (the caller is responsible for their validity).
/// @return Encoded length, errc::no_resources if @p out is too small, errc::invalid_argument for
///         an invalid timestamp, an unknown type or a TLV suffix that makes the length exceed
///         65535 or is not a valid TLV sequence.
[[nodiscard]] result<size_t> encode(const message& msg, std::span<uint8_t> out) noexcept;

// ── TLVs ────────────────────────────────────────────────────────

/// TLV types referenced by this module ([LPTP] tlv.h).
namespace tlv_type
{
inline constexpr uint16_t management = 0x0001;
inline constexpr uint16_t management_error_status = 0x0002;
inline constexpr uint16_t organization_extension = 0x0003;
inline constexpr uint16_t path_trace = 0x0008;
} // namespace tlv_type

struct tlv_view
{
    uint16_t type{0};
    std::span<const uint8_t> value{};
};

/// @brief Forward iterator over a TLV suffix. Stops (returns false) at the end or at the first
///        structurally invalid TLV; @ref error() then distinguishes the two.
class tlv_reader
{
public:
    explicit constexpr tlv_reader(std::span<const uint8_t> suffix) noexcept
        : m_rest(suffix)
    {
    }

    [[nodiscard]] bool next(tlv_view& out) noexcept;

    /// @brief errc::ok after a clean end, errc::malformed after a structural error.
    [[nodiscard]] constexpr errc error() const noexcept
    {
        return m_error;
    }

private:
    std::span<const uint8_t> m_rest;
    errc m_error{errc::ok};
};

/// @brief Validate a TLV suffix with the rules in the file comment.
/// @return errc::ok or errc::malformed.
[[nodiscard]] errc validate_tlvs(std::span<const uint8_t> suffix) noexcept;

/// @brief Sequence-id helpers (serial arithmetic modulo 2^16).
namespace sequence
{
/// @brief Signed distance from @p from to @p to in [-32768, 32767].
[[nodiscard]] constexpr int32_t distance(uint16_t from, uint16_t to) noexcept
{
    const auto d = static_cast<uint16_t>(to - from);
    return d >= 0x8000U ? static_cast<int32_t>(d) - 0x10000 : static_cast<int32_t>(d);
}

/// @brief True when @p candidate is a duplicate of, or older than, @p last by at most
///        @p window positions (Chronos decision: anything further back is treated as a sender
///        restart and accepted).
[[nodiscard]] constexpr bool is_stale(uint16_t last, uint16_t candidate, int32_t window) noexcept
{
    const int32_t d = distance(last, candidate);
    return d <= 0 && d >= -window;
}
} // namespace sequence

} // namespace chronos::ptp
