// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file nts.hpp
/// @brief Client-side NTS extension-field handling for NTPv4 (RFC 8915 §5.3-§5.7).
///
/// Implemented: Unique Identifier, NTS Cookie and Cookie Placeholder fields in requests; the
/// NTS Authenticator and Encrypted Extension Fields field (sealing requests, opening responses,
/// RFC 8915 §5.6 nonce padding); cookie refill from the encrypted part of responses; the NTSN
/// kiss code with the Unique Identifier check. NTS-KE application records run over an injected
/// secure stream (@ref nts_ke.hpp); TLS itself stays integrator-owned. Not implemented: the
/// NTS server side and cookie construction (RFC 8915 §6). See crypto.hpp for the initial
/// trusted-time problem.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/ntp/crypto.hpp"
#include "chronos/ntp/packet.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::ntp
{

inline constexpr size_t k_nts_unique_id_size = 32;   ///< RFC 8915 §5.3 minimum.
inline constexpr uint8_t k_nts_max_placeholders = 7; ///< RFC 8915 §5.7 SHOULD NOT exceed.
inline constexpr uint8_t k_nts_cookie_target = 8;    ///< RFC 8915 §5.7 cookies to keep.

/// @brief NTS dependencies of one server association. Both pointers must outlive it.
struct nts_binding
{
    nts_aead* aead{nullptr};
    nts_cookie_store* cookies{nullptr};
};

/// @brief Per-association NTS state: the outstanding unique identifier and NAK status.
class nts_client
{
public:
    explicit nts_client(nts_binding binding) noexcept
        : m_binding(binding)
    {
    }

    [[nodiscard]] bool configured() const noexcept
    {
        return m_binding.aead != nullptr && m_binding.cookies != nullptr;
    }

    /// @brief Append Unique Identifier, Cookie, Placeholder and Authenticator fields to a request
    ///        whose header occupies [0, length). Placeholders are reduced if space is short.
    /// @return errc::ok with @p length advanced; errc::not_found when no cookie is left (NTS-KE
    ///         must run again); errc::no_resources when the buffer cannot hold the fields; any
    ///         random/AEAD error. On error nothing must be sent.
    [[nodiscard]] errc append_request(std::span<uint8_t> buffer, size_t& length,
                                      random_source& rng) noexcept;

    /// @brief Verify an NTS-protected response for the outstanding request and store the
    ///        returned cookies. @p scratch receives decrypted plaintext.
    /// @return errc::ok; errc::rejected (missing/mismatched unique id, authentication failure,
    ///         unprotected response); errc::malformed (field structure).
    [[nodiscard]] errc verify_response(const packet_view& packet,
                                       std::span<uint8_t> scratch) noexcept;

    /// @brief RFC 8915 §5.7: a KoD is acted on only if it echoes the outstanding unique id.
    [[nodiscard]] bool kod_matches(const packet_view& packet) const noexcept;

    /// @brief True after a successful append_request until verify_response / clear_pending.
    [[nodiscard]] bool request_pending() const noexcept
    {
        return m_pending;
    }

    /// @brief Forget the outstanding request (after a response or a new poll).
    void clear_pending() noexcept
    {
        m_pending = false;
    }

    /// @brief Set when an NTSN kiss code was accepted; the integrator should rerun NTS-KE if no
    ///        valid response follows. Cleared by note_rekeyed().
    [[nodiscard]] bool nak_received() const noexcept
    {
        return m_nak;
    }
    void note_nak() noexcept
    {
        m_nak = true;
    }
    void note_rekeyed() noexcept
    {
        m_nak = false;
    }

    /// @brief Cookies received but refused by the store (store full).
    [[nodiscard]] uint32_t cookies_dropped() const noexcept
    {
        return m_cookies_dropped;
    }

private:
    [[nodiscard]] bool uid_matches(std::span<const uint8_t> body) const noexcept;

    nts_binding m_binding;
    std::array<uint8_t, k_nts_unique_id_size> m_uid{};
    uint32_t m_cookies_dropped{0};
    bool m_pending{false};
    bool m_nak{false};
};

} // namespace chronos::ntp
