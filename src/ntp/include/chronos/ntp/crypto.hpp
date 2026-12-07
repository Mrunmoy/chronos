// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file crypto.hpp
/// @brief Injected randomness and cryptography used by the NTP client and server.
///
/// Chronos contains no cryptographic primitives. Integrators supply them through these
/// interfaces (for example from mbedTLS, a hardware engine or a TLS stack that already ran
/// NTS-KE). All methods are called from the protocol's execution context, never from interrupt
/// context, and must not call back into Chronos.
///
/// Initial trusted time (bootstrap problem): validating the certificates of an NTS-KE server
/// (RFC 8915 §4) needs the current time, but the time is what NTS is meant to provide. Chronos
/// does not solve this inside the protocol. The recommended deployment is:
/// * keep a lower bound on time that only moves forward (RTC, persisted "last known good" time,
///   or the firmware build date) and validate certificates against "not before"/"not after"
///   checks evaluated at that bound;
/// * accept network time only if it is not earlier than that bound and, until the first
///   authenticated exchange succeeds, treat any unauthenticated observation as
///   trust_level::unauthenticated so the discipline policy can refuse to step on it;
/// * use @ref era_pivot set from the same bound so that wire timestamps can never decode to an
///   instant before it.
/// The NTS-KE handshake itself (TLS 1.3, ALPN "ntske/1") is outside Chronos.

#pragma once

#include "chronos/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::ntp
{

/// @brief Source of unpredictable bytes (client transmit timestamps, NTS unique identifiers and
///        nonces). Must be cryptographically secure where spoofing resistance matters (RFC 4086).
class random_source
{
public:
    /// @return errc::ok when @p out was completely filled; any error aborts the operation that
    ///         needed the bytes (nothing is sent with predictable values).
    [[nodiscard]] virtual errc fill(std::span<uint8_t> out) noexcept = 0;

protected:
    ~random_source() = default;
};

/// @brief Symmetric-key MAC for the RFC 5905 §7.3 MAC trailer.
///
/// The provider owns keys and algorithms: RFC 8573 requires AES-128-CMAC (16-octet tag); legacy
/// keyed MD5 is MD5(key || message) and SHA-1 variants produce 20 octets. Chronos compares
/// digests in constant time.
class mac_provider
{
public:
    /// @return Digest length in octets for @p key_id (16 or 20), or 0 if the key is unknown or
    ///         not trusted.
    [[nodiscard]] virtual size_t digest_size(uint32_t key_id) const noexcept = 0;

    /// @brief Compute the MAC of @p message (the packet up to, not including, the key id).
    /// @param out Exactly digest_size(key_id) octets.
    [[nodiscard]] virtual errc compute(uint32_t key_id, std::span<const uint8_t> message,
                                       std::span<uint8_t> out) noexcept = 0;

protected:
    ~mac_provider() = default;
};

/// @brief AEAD bound to the keys of one NTS association (RFC 8915 §5.1, §5.6).
///
/// seal() uses the client-to-server key, open() the server-to-client key. The ciphertext format
/// is the algorithm's (for AEAD_AES_SIV_CMAC_256 the 16-octet SIV followed by the encrypted
/// text).
class nts_aead
{
public:
    /// @brief Nonce length the client uses (octets, > 0).
    [[nodiscard]] virtual size_t nonce_size() const noexcept = 0;
    /// @brief Maximum nonce length permitted by the algorithm (RFC 5116 N_MAX).
    [[nodiscard]] virtual size_t max_nonce_size() const noexcept = 0;
    /// @brief Ciphertext expansion (tag length) in octets.
    [[nodiscard]] virtual size_t overhead() const noexcept = 0;

    /// @brief Encrypt and authenticate. @p out has plaintext.size() + overhead() octets.
    [[nodiscard]] virtual errc seal(std::span<const uint8_t> nonce,
                                    std::span<const uint8_t> associated_data,
                                    std::span<const uint8_t> plaintext,
                                    std::span<uint8_t> out) noexcept = 0;

    /// @brief Authenticate and decrypt. @p out has at least ciphertext.size() - overhead()
    ///        octets. @return errc::ok or errc::rejected on authentication failure.
    [[nodiscard]] virtual errc open(std::span<const uint8_t> nonce,
                                    std::span<const uint8_t> associated_data,
                                    std::span<const uint8_t> ciphertext,
                                    std::span<uint8_t> out) noexcept = 0;

protected:
    ~nts_aead() = default;
};

/// @brief Storage for NTS cookies, filled by NTS-KE and refilled from server responses.
class nts_cookie_store
{
public:
    /// @return Number of unused cookies held.
    [[nodiscard]] virtual size_t count() const noexcept = 0;

    /// @brief Remove the oldest cookie into @p out.
    /// @return Its length, errc::not_found when empty, errc::no_resources if @p out is small.
    [[nodiscard]] virtual result<size_t> take(std::span<uint8_t> out) noexcept = 0;

    /// @brief Store a cookie received from the server. Implementations bound their capacity
    ///        and return errc::no_resources when full (the cookie is then dropped).
    [[nodiscard]] virtual errc put(std::span<const uint8_t> cookie) noexcept = 0;

protected:
    ~nts_cookie_store() = default;
};

/// @brief Constant-time equality of two byte strings of the same length.
[[nodiscard]] constexpr bool constant_time_equal(std::span<const uint8_t> a,
                                                 std::span<const uint8_t> b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    uint8_t acc = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        acc = static_cast<uint8_t>(acc | (a[i] ^ b[i]));
    }
    return acc == 0U;
}

} // namespace chronos::ntp
