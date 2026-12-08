// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file nts_ke.hpp
/// @brief NTS Key Establishment (RFC 8915 §4) over an *injected* secure byte stream.
///
/// Chronos does not link TLS. The integrator supplies:
/// * @ref secure_stream — already negotiated TLS 1.3 (or equivalent) with ALPN `ntske/1`;
/// * @ref nts_exporter — TLS exporter (RFC 5705 / TLS 1.3 exporter) for NTS key schedule.
///
/// This module speaks the NTS-KE application records, installs C2S/S2C key material into an
/// integrator-owned @ref nts_aead via @ref nts_aead_installer, and fills @ref nts_cookie_store.
/// Toy AEAD used by NTP sim-peer tests is *not* an NTS-KE product; keep it out of production
/// installer paths.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/ntp/crypto.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::ntp
{

/// @brief Bidirectional reliable stream already secured by the integrator (TLS 1.3, etc.).
class secure_stream
{
public:
    [[nodiscard]] virtual errc write_all(std::span<const uint8_t> data) noexcept = 0;
    [[nodiscard]] virtual errc read_exact(std::span<uint8_t> out) noexcept = 0;

protected:
    ~secure_stream() = default;
};

/// @brief TLS exporter for NTS key schedule (RFC 8915 §4.2).
///
/// label = "EXPORTER-network-time-security/1"; context = 2-octet next-protocol || 2-octet AEAD id
/// (network byte order), as in RFC 8915. @p out receives 2 * key_length octets (C2S || S2C).
class nts_exporter
{
public:
    [[nodiscard]] virtual errc export_keys(std::span<const uint8_t> context,
                                           std::span<uint8_t> out) noexcept = 0;

protected:
    ~nts_exporter() = default;
};

/// @brief Receives negotiated AEAD id and raw C2S/S2C key bytes after a successful KE.
///
/// Production installers construct a real AEAD (e.g. AES-SIV). Must not be wired to the NTP
/// sim-peer toy AEAD.
class nts_aead_installer
{
public:
    [[nodiscard]] virtual errc install(uint16_t aead_id, std::span<const uint8_t> c2s_key,
                                       std::span<const uint8_t> s2c_key) noexcept = 0;

protected:
    ~nts_aead_installer() = default;
};

// ── RFC 8915 §4 record types ────────────────────────────────────

inline constexpr uint16_t k_nts_ke_end_of_message = 0;
inline constexpr uint16_t k_nts_ke_next_protocol = 1;
inline constexpr uint16_t k_nts_ke_error = 2;
inline constexpr uint16_t k_nts_ke_warning = 3;
inline constexpr uint16_t k_nts_ke_aead_algo = 4;
inline constexpr uint16_t k_nts_ke_new_cookie_ntp = 5;
inline constexpr uint16_t k_nts_ke_ntp_server = 6;
inline constexpr uint16_t k_nts_ke_ntp_port = 7;

inline constexpr uint16_t k_nts_proto_ntpv4 = 0;           ///< Next Protocol: NTPv4
inline constexpr uint16_t k_nts_aead_aes_siv_cmac_256 = 15; ///< IANA AEAD_AES_SIV_CMAC_256

inline constexpr size_t k_nts_ke_max_record_body = 1024;
inline constexpr size_t k_nts_ke_max_cookies = 8;
inline constexpr size_t k_nts_ke_aes_siv_key_octets = 32; ///< per direction for AEAD 15

struct nts_ke_result
{
    uint16_t next_protocol{k_nts_proto_ntpv4};
    uint16_t aead_id{k_nts_aead_aes_siv_cmac_256};
    uint16_t ntp_port{123};
    uint8_t cookies{0};
    bool has_server_name{false};
    std::array<char, 255> server_name{};
};

/// @brief Encode one NTS-KE record into @p out; advances @p length.
[[nodiscard]] errc nts_ke_append_record(std::span<uint8_t> out, size_t& length, bool critical,
                                        uint16_t type, std::span<const uint8_t> body) noexcept;

/// @brief Parse the next record at @p in[offset]; updates @p offset past the record.
struct nts_ke_record_view
{
    bool critical{false};
    uint16_t type{0};
    std::span<const uint8_t> body{};
};
[[nodiscard]] result<nts_ke_record_view> nts_ke_parse_record(std::span<const uint8_t> in,
                                                             size_t& offset) noexcept;

/// @brief Client NTS-KE over @p stream. On success installs keys and stores cookies.
///
/// Sends: Next Protocol Negotiation (NTPv4), AEAD Algorithm Negotiation (preferred list),
/// End of Message. Reads server records until End of Message; requires Next Protocol, AEAD,
/// and at least one New Cookie for NTPv4. Then exports keys and calls @p installer.
[[nodiscard]] errc nts_ke_client_run(secure_stream& stream, nts_exporter& exporter,
                                     nts_aead_installer& installer, nts_cookie_store& cookies,
                                     nts_ke_result& out,
                                     std::span<const uint16_t> preferred_aeads = {}) noexcept;

} // namespace chronos::ntp
