// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file peer.hpp
/// @brief One client (mode 3) association: request construction, response validation,
///        Kiss-o'-Death handling, reachability and poll scheduling. Transport-free; the SNTP and
///        NTP clients drive it.
///
/// Behaviour and sources:
/// * Requests follow draft-ietf-ntp-data-minimization-04 §3 (first octet 0x23, precision 0x20,
///   all other fields zero) with a uniformly random transmit timestamp. The local transmit time
///   never leaves the host, which also protects against off-path spoofing (RFC 8633 §5.3,
///   RFC 5905 §8 "bogus" test). Client source-port randomisation (RFC 9109) is the transport's
///   job: Chronos never chooses ports.
/// * Response tests (RFC 5905 §8, A.5.1, Figure 22): source address, mode 4, version 1..4,
///   request outstanding, non-zero transmit, duplicate transmit, origin == our cookie, then
///   MAC/NTS verification, then the header tests in compute_sample(). The cookie is cleared
///   after the first matching response so a replay of it is rejected. Responses that fail the
///   origin or authentication tests leave the outstanding request intact (RFC 9769 §2), so a
///   spoofed packet cannot suppress the genuine reply.
/// * Kiss-o'-Death (RFC 5905 §7.4 with erratum 3007, RFC 8633 §5.4): acted on only with a
///   valid origin (and, for NTS, a matching unique identifier). DENY/RSTR stop the association
///   until restart(); RATE raises the poll exponent by at least one, to at most 13; NTSN marks
///   the NTS state for rekeying; other codes are ignored. A KoD is accepted without MAC because
///   servers commonly cannot authenticate it; it can only slow or stop polling.
/// * Polling (RFC 5905 §13, A.5.7.1 and A.5.7.2): 8-bit reach register shifted per poll; after
///   UNREACH (24) unanswered polls the poll exponent doubles per poll up to max_poll; optional
///   initial burst (BCOUNT 8 at 2 s) when unreachable. The poll exponent is never below 4
///   (RFC 4330 §10 "MUST NOT ... less than 15 seconds"). The A.5.7.1 skeleton's double
///   increment of the unreach counter is not reproduced.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/ntp/crypto.hpp"
#include "chronos/ntp/nts.hpp"
#include "chronos/ntp/on_wire.hpp"
#include "chronos/ntp/packet.hpp"
#include "chronos/sync/observation.hpp"
#include "chronos/sync/transport.hpp"

#include <cstdint>
#include <span>

namespace chronos::ntp
{

/// @brief Configuration of one server association. No server is built in.
struct server_config
{
    sync::endpoint address{};   ///< Server address and port (normally k_port).
    sync::reference_id id{0};   ///< Identifier used in status reports for this server.
    int8_t min_poll{6};         ///< RFC 5905 §7.3 suggested default minimum (64 s), >= 4.
    int8_t max_poll{10};        ///< RFC 5905 §7.3 suggested default maximum (1024 s), <= 17.
    bool initial_burst{false};  ///< "iburst": 8 requests 2 s apart while unreachable.
    uint32_t key_id{0};         ///< Non-zero: MAC-authenticate requests and responses.
    nts_binding nts{};          ///< Both pointers set: NTS-protect the association.
};

/// @brief Dependencies shared by all associations of a client; must outlive them.
struct peer_environment
{
    const core::clock_reader* clock{nullptr};
    random_source* rng{nullptr};
    mac_provider* macs{nullptr};             ///< Required when any key_id is non-zero.
    int8_t precision{-20};                   ///< log2 s of the local clock read precision.
    era_pivot fallback_pivot{k_default_era_pivot};
};

/// @brief Lifecycle state of an association.
enum class peer_state : uint8_t
{
    idle,          ///< Not started.
    active,        ///< Polling.
    denied,        ///< Stopped by KoD DENY/RSTR (RFC 5905 §7.4 a.).
    misconfigured, ///< Cannot form valid requests (bad poll range, missing key or provider).
};

struct peer_stats
{
    uint32_t requests{0};
    uint32_t send_failures{0};
    uint32_t responses{0};
    uint32_t accepted{0};
    uint32_t malformed{0};
    uint32_t bogus_origin{0};
    uint32_t duplicate{0};
    uint32_t unsolicited{0};
    uint32_t auth_failed{0};
    uint32_t kod_rate{0};
    uint32_t kod_deny{0};
    uint32_t kod_other{0};
    uint32_t unsynchronised{0};
    uint32_t bad_header{0};
    uint32_t bad_timestamps{0};
};

/// @brief Outcome of processing one received packet.
struct peer_result
{
    response_status status{response_status::malformed};
    sample measurement{};                ///< Valid when status == accepted.
    trust_level trust{trust_level::unauthenticated};
};

class peer
{
public:
    // ── construction ────────────────────────────────────────────

    peer() noexcept = default;

    /// @brief Bind configuration and environment; resets all state to idle.
    /// @return errc::invalid_argument for an invalid poll range or inconsistent security setup.
    [[nodiscard]] errc configure(const server_config& config,
                                 const peer_environment& env) noexcept;

    // ── lifecycle ───────────────────────────────────────────────

    /// @brief Begin polling (first poll due at @p now). Clears a previous DENY.
    void start(monotonic_time now) noexcept;
    void stop() noexcept;
    /// @brief Transport lost: forget the outstanding request, keep the schedule.
    void suspend() noexcept;

    // ── polling ─────────────────────────────────────────────────

    /// @brief Next instant a request is due; monotonic_time::max() when not polling.
    [[nodiscard]] monotonic_time next_poll() const noexcept;

    /// @brief Build the next request into @p buffer and make it the outstanding one.
    /// @return Its length; errc::invalid_state when not active; random/MAC/NTS errors (the
    ///         association becomes misconfigured if the key is unknown).
    [[nodiscard]] result<size_t> prepare_request(std::span<uint8_t> buffer) noexcept;

    /// @brief Record the transport's verdict on the prepared request.
    /// @param send_status Result of datagram_transport::send(). errc::ok and errc::would_block
    ///        count as a poll (would_block as a lost packet, so a full queue is not retried in a
    ///        busy loop); errc::unavailable discards the request without consuming a poll;
    ///        any other error (including a request that could not be built) is a lost poll.
    void commit_poll(monotonic_time now, errc send_status) noexcept;

    /// @brief Transmit completion: a failure discards the outstanding request; a software
    ///        timestamp replaces T1.
    void on_tx_complete(errc status, const sync::transport_timestamp& tx_time) noexcept;

    // ── receive ─────────────────────────────────────────────────

    /// @brief Validate a packet from @p from received at local monotonic @p t4.
    /// @param scratch Buffer for NTS plaintext (cookies), at least the packet size.
    [[nodiscard]] peer_result process(const packet_view& packet, const sync::endpoint& from,
                                      monotonic_time t4, std::span<uint8_t> scratch) noexcept;

    // ── poll control ────────────────────────────────────────────

    /// @brief System poll exponent used while reachable (e.g. from the discipline loop);
    ///        clamped to [min_poll, max_poll].
    void set_poll_target(int8_t exponent) noexcept;

    // ── observers ───────────────────────────────────────────────

    [[nodiscard]] const server_config& config() const noexcept
    {
        return m_config;
    }
    [[nodiscard]] peer_state state() const noexcept
    {
        return m_state;
    }
    [[nodiscard]] uint8_t reach() const noexcept
    {
        return m_reach;
    }
    [[nodiscard]] int8_t poll_exponent() const noexcept
    {
        return m_hpoll;
    }
    [[nodiscard]] bool request_outstanding() const noexcept
    {
        return !m_cookie.is_zero();
    }
    /// @brief Status for observation_sink::on_reference_status.
    [[nodiscard]] sync::reference_status status() const noexcept
    {
        return m_status;
    }
    [[nodiscard]] const peer_stats& stats() const noexcept
    {
        return m_stats;
    }
    [[nodiscard]] bool nts_rekey_needed() const noexcept
    {
        return m_nts.nak_received();
    }
    [[nodiscard]] const nts_client& nts() const noexcept
    {
        return m_nts;
    }

private:
    [[nodiscard]] era_pivot current_pivot() const noexcept;
    [[nodiscard]] response_status verify_auth(const packet_view& packet,
                                              std::span<uint8_t> scratch) noexcept;
    void handle_kod(const header& h) noexcept;
    void schedule_next(monotonic_time now) noexcept;

    server_config m_config{};
    peer_environment m_env{};
    nts_client m_nts{nts_binding{}};
    peer_stats m_stats{};
    monotonic_time m_next_poll{monotonic_time::max()};
    monotonic_time m_t1{};
    timestamp64 m_cookie{};        ///< Transmit timestamp of the outstanding request.
    timestamp64 m_last_transmit{}; ///< Server transmit of the last accepted response.
    peer_state m_state{peer_state::idle};
    sync::reference_status m_status{sync::reference_status::inactive};
    int8_t m_hpoll{6};
    int8_t m_poll_target{6};
    int8_t m_rate_floor{0};
    uint8_t m_reach{0};
    uint8_t m_unreach{0};
    uint8_t m_burst_left{0};
    uint8_t m_polls_unanswered{0};
    bool m_t1_from_transport{false};
};

} // namespace chronos::ntp
