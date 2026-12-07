// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file packet.hpp
/// @brief NTP packet codec: 48-octet header, extension fields and MAC trailer.
///
/// Sources: RFC 5905 §7.3 (header), §7.4 (Kiss-o'-Death), §7.5 as replaced by RFC 7822 §3
/// (extension fields), RFC 5905 erratum 3627 and RFC 5906 §10 (how the parser tells a MAC from
/// an extension field), RFC 9748 (field type registry).
///
/// Parsing rule after the header (remaining length r, all lengths in octets):
/// * r == 0: done;
/// * r == 4: crypto-NAK (key identifier only);
/// * r == 20 or r == 24: MAC (key identifier + 16- or 20-octet digest);
/// * r > 24: an extension field, which must be at least 16 octets, a multiple of 4 and fit;
/// * anything else is malformed.
/// RFC 7822 §7.5.1.4 requires the last extension field of a MAC-less packet to be at least 28
/// octets, which is what makes this rule unambiguous. NTPv3 (RFC 1305) packets use the same
/// layout without extension fields, so they parse with the same rule.
///
/// Decoding never reads outside the given span and is bounded by @ref parse_limits.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/ntp/timestamp.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::ntp
{

// ── protocol constants (RFC 5905 §7.2) ──────────────────────────

inline constexpr uint16_t k_port = 123;
inline constexpr uint8_t k_version = 4;
inline constexpr size_t k_header_size = 48;
inline constexpr uint8_t k_max_stratum = 16;
inline constexpr int8_t k_min_poll = 4;  ///< 16 s; also the RFC 4330 §10 absolute floor.
inline constexpr int8_t k_max_poll = 17; ///< 36 h.
inline constexpr size_t k_crypto_nak_size = 4;
inline constexpr size_t k_max_mac_size = 24; ///< RFC 7822 §7.5.1.3 (key id + 20-octet digest).
inline constexpr size_t k_min_extension_size = 16;
inline constexpr size_t k_min_last_extension_size = 28; ///< RFC 7822 §7.5.1.4, MAC-less packets.

/// @brief Association / packet mode (RFC 5905 Figure 10).
enum class mode : uint8_t
{
    reserved = 0,
    symmetric_active = 1,
    symmetric_passive = 2,
    client = 3,
    server = 4,
    broadcast = 5,
    control = 6,
    private_use = 7,
};

/// @brief Four ASCII characters packed big-endian, as used for kiss codes and stratum-1 refids.
[[nodiscard]] constexpr uint32_t ascii_id(const char (&s)[5]) noexcept
{
    return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24U) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16U) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8U) |
           static_cast<uint32_t>(static_cast<uint8_t>(s[3]));
}

/// @brief Kiss codes with protocol significance (RFC 5905 §7.4, RFC 8915 §5.7).
namespace kiss
{
inline constexpr uint32_t deny = ascii_id("DENY");
inline constexpr uint32_t rstr = ascii_id("RSTR");
inline constexpr uint32_t rate = ascii_id("RATE");
inline constexpr uint32_t ntsn = ascii_id("NTSN");
} // namespace kiss

/// @brief Extension field types used by Chronos (RFC 9748 registry).
namespace field_type
{
inline constexpr uint16_t unique_identifier = 0x0104;
inline constexpr uint16_t nts_cookie = 0x0204;
inline constexpr uint16_t nts_cookie_placeholder = 0x0304;
inline constexpr uint16_t nts_authenticator = 0x0404;
} // namespace field_type

// ── header ──────────────────────────────────────────────────────

/// @brief Decoded NTP header (RFC 5905 Figure 8). Field values are kept as on the wire.
struct header
{
    leap_indicator leap{leap_indicator::none};
    uint8_t version{k_version};
    ntp::mode mode{ntp::mode::client};
    uint8_t stratum{0};
    int8_t poll{0};
    int8_t precision{0};
    short_format root_delay{};
    short_format root_dispersion{};
    uint32_t reference_id{0};
    timestamp64 reference{};
    timestamp64 origin{};
    timestamp64 receive{};
    timestamp64 transmit{};

    [[nodiscard]] constexpr bool operator==(const header&) const noexcept = default;

    /// @brief Stratum 0 is a Kiss-o'-Death message; reference_id then holds the kiss code.
    [[nodiscard]] constexpr bool is_kiss_of_death() const noexcept
    {
        return stratum == 0U;
    }
};

/// @brief Serialise @p h into the first 48 octets of @p out.
/// @return errc::ok, or errc::no_resources if @p out is shorter than the header.
[[nodiscard]] errc encode_header(const header& h, std::span<uint8_t> out) noexcept;

/// @brief Decode the first 48 octets of @p in (no validation beyond length).
[[nodiscard]] result<header> decode_header(std::span<const uint8_t> in) noexcept;

// ── extension fields and MAC ────────────────────────────────────

/// @brief One extension field inside a parsed packet; spans view the caller's buffer.
struct extension_field
{
    uint16_t type{0};
    std::span<const uint8_t> body{};  ///< Value plus padding (length - 4 octets).
    std::span<const uint8_t> whole{}; ///< Entire field including type and length.
    size_t offset{0};                 ///< Offset of the field from the start of the packet.
};

/// @brief MAC trailer (RFC 5905 §7.3). A crypto-NAK has a key id of zero and an empty digest.
struct mac_trailer
{
    bool present{false};
    uint32_t key_id{0};
    std::span<const uint8_t> digest{};
    size_t offset{0}; ///< Offset of the key id; the MAC covers [0, offset).

    [[nodiscard]] constexpr bool is_crypto_nak() const noexcept
    {
        return present && digest.empty();
    }
};

/// @brief Bounds enforced while parsing untrusted packets.
struct parse_limits
{
    uint16_t max_extension_fields{16};
    size_t max_packet_size{1232}; ///< Larger datagrams are rejected outright.
};

/// @brief Structurally validated packet; all spans view the caller's buffer, which must outlive
///        the view.
struct packet_view
{
    header hdr{};
    std::span<const uint8_t> bytes{};      ///< The whole packet.
    std::span<const uint8_t> extensions{}; ///< Region holding all extension fields.
    mac_trailer mac{};
    uint16_t extension_count{0};
};

/// @brief Decode and structurally validate a packet (header, extension fields, MAC).
/// @return errc::malformed for any length/alignment violation, errc::rejected when a
///         parse_limits bound is exceeded.
[[nodiscard]] result<packet_view> parse_packet(std::span<const uint8_t> in,
                                               const parse_limits& limits = {}) noexcept;

/// @brief Forward iterator over a validated sequence of extension fields.
///
/// @p relaxed selects the RFC 8915 §5.6 rule for fields carried inside NTS ciphertext: any
/// length that is a non-zero multiple of 4 octets (minimum 4) is accepted.
class extension_reader
{
public:
    explicit extension_reader(std::span<const uint8_t> region, size_t base_offset = 0,
                              bool relaxed = false) noexcept
        : m_region(region)
        , m_base(base_offset)
        , m_relaxed(relaxed)
    {
    }

    /// @return errc::ok with @p out filled, errc::not_found at the end, errc::malformed on a
    ///         structural error (iteration stops).
    [[nodiscard]] errc next(extension_field& out) noexcept;

private:
    std::span<const uint8_t> m_region;
    size_t m_base{0};
    size_t m_pos{0};
    bool m_relaxed{false};
    bool m_failed{false};
};

/// @brief Append an extension field (type, length, body, zero padding) at @p length.
/// @param min_size Minimum total field length (16, or 28 for the last field of a MAC-less
///        packet); the body is zero-padded up to it.
/// @return errc::ok with @p length advanced, errc::no_resources if @p out is too small,
///         errc::invalid_argument if the field would exceed 65532 octets.
[[nodiscard]] errc append_extension(std::span<uint8_t> out, size_t& length, uint16_t type,
                                    std::span<const uint8_t> body,
                                    size_t min_size = k_min_extension_size) noexcept;

// ── byte helpers ────────────────────────────────────────────────

[[nodiscard]] constexpr uint16_t load_be16(const uint8_t* p) noexcept
{
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8U) | p[1]);
}
[[nodiscard]] constexpr uint32_t load_be32(const uint8_t* p) noexcept
{
    return (static_cast<uint32_t>(p[0]) << 24U) | (static_cast<uint32_t>(p[1]) << 16U) |
           (static_cast<uint32_t>(p[2]) << 8U) | static_cast<uint32_t>(p[3]);
}
constexpr void store_be16(uint8_t* p, uint16_t v) noexcept
{
    p[0] = static_cast<uint8_t>(v >> 8U);
    p[1] = static_cast<uint8_t>(v);
}
constexpr void store_be32(uint8_t* p, uint32_t v) noexcept
{
    p[0] = static_cast<uint8_t>(v >> 24U);
    p[1] = static_cast<uint8_t>(v >> 16U);
    p[2] = static_cast<uint8_t>(v >> 8U);
    p[3] = static_cast<uint8_t>(v);
}

} // namespace chronos::ntp
