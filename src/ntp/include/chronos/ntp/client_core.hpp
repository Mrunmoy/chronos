// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file client_core.hpp
/// @brief Transport plumbing shared by the SNTP and NTP clients.
///
/// Execution model: Chronos owns no thread. The integrator calls service() from its network
/// context when the returned deadline is reached (and after attach()); transport callbacks
/// arrive in the same context (datagram_transport guarantees they are never concurrent with each
/// other, and the integrator must not run service() concurrently with them). Received packets
/// are processed inside on_receive(), which is also where observations are delivered.
///
/// Transport lifecycle (mission §12): while the transport is unavailable or failed no request
/// is built or queued and service() returns monotonic_time::max(), so nothing polls; every
/// association reports reference_status::unreachable. When the transport becomes available the
/// associations resume at their existing schedule (immediately if overdue) and the optional
/// service_notifier is invoked so the integrator can call service(). detach() cancels
/// outstanding requests; per the transport contract no callback follows it.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/ntp/crypto.hpp"
#include "chronos/ntp/packet.hpp"
#include "chronos/ntp/peer.hpp"
#include "chronos/sync/observation.hpp"
#include "chronos/sync/transport.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::ntp
{

/// @brief Default buffer size for requests and NTS plaintext: fits an NTS request with a
///        cookie and placeholders below the IPv6 minimum MTU payload (RFC 8915 §5.7).
inline constexpr size_t k_default_buffer_size = 1232;

/// @brief Optional hook telling the integrator that service() should run soon (the next
///        deadline moved earlier from inside a transport callback).
class service_notifier
{
public:
    virtual void notify_service_due() noexcept = 0;

protected:
    ~service_notifier() = default;
};

/// @brief Options shared by both clients.
struct client_options
{
    int8_t precision{-20}; ///< log2 s of the local clock read precision (RFC 5905 §7.3).
    /// Lower bound for era mapping of server timestamps; raised to "now - 68 years" when the
    /// local realtime is synchronised (see on_wire.hpp, crypto.hpp).
    era_pivot fallback_pivot{k_default_era_pivot};
    parse_limits limits{};
    mac_provider* macs{nullptr};          ///< Required when a server uses key_id.
    service_notifier* notifier{nullptr};
};

struct client_stats
{
    uint32_t received{0};
    uint32_t malformed{0};
    uint32_t unmatched{0}; ///< From an address that is not a configured server.
    uint32_t send_unavailable{0};
    uint32_t send_would_block{0};
    uint32_t send_rejected{0};
    uint32_t cancelled{0}; ///< Requests cancelled by detach().
};

/// @brief Base of the SNTP and NTP clients. Not used directly.
class client_core : public sync::transport_observer
{
public:
    client_core(const client_core&) = delete;
    client_core& operator=(const client_core&) = delete;
    client_core(client_core&&) = delete;
    client_core& operator=(client_core&&) = delete;

    // ── transport lifecycle ─────────────────────────────────────

    /// @brief Attach to @p transport and start the configured associations.
    /// @return errc::ok, errc::busy (transport has another observer or this client is already
    ///         attached), errc::invalid_state (nothing configured).
    [[nodiscard]] errc attach(sync::datagram_transport& transport) noexcept;

    /// @brief Cancel outstanding requests and detach. Idempotent. Associations stop and report
    ///        reference_status::inactive.
    void detach() noexcept;

    [[nodiscard]] bool attached() const noexcept
    {
        return m_transport != nullptr;
    }
    [[nodiscard]] bool transport_available() const noexcept
    {
        return m_available;
    }

    // ── execution ───────────────────────────────────────────────

    /// @brief Send every request that is due and return the next deadline
    ///        (monotonic_time::max() when nothing is scheduled).
    [[nodiscard]] monotonic_time service() noexcept;

    [[nodiscard]] const client_stats& stats() const noexcept
    {
        return m_stats;
    }

    // ── sync::transport_observer ────────────────────────────────
    // Defined inline so this class has no key function: its type information is then emitted
    // wherever it is needed, and code built with RTTI can derive from a library built without.

    void on_transport_state(sync::transport_state state) noexcept override
    {
        handle_transport_state(state);
    }
    void on_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                    const sync::transport_timestamp& rx_time) noexcept override
    {
        handle_receive(source, payload, rx_time);
    }
    void on_tx_complete(uint32_t token, errc status,
                        const sync::transport_timestamp& tx_time) noexcept override
    {
        handle_tx_complete(token, status, tx_time);
    }

public:
    /// @brief Largest number of associations one client can drive (token encoding).
    static constexpr size_t k_max_peers_tracked = 64;

protected:
    client_core(const core::clock_reader& clock, random_source& rng, sync::observation_sink& sink,
                std::span<uint8_t> tx_buffer, std::span<uint8_t> scratch) noexcept;
    ~client_core();

    [[nodiscard]] virtual size_t peer_count() const noexcept = 0;
    [[nodiscard]] virtual peer& peer_at(size_t index) noexcept = 0;
    /// @brief An accepted measurement from association @p index.
    virtual void on_sample(size_t index, const peer_result& r) noexcept = 0;
    /// @brief Association @p index just sent a poll (used for clock-filter staleness).
    virtual void on_polled(size_t index, monotonic_time now) noexcept = 0;
    /// @brief Detach/stop hook for derived state.
    virtual void on_stopped() noexcept = 0;

    void report_status(size_t index) noexcept;
    void report_all() noexcept;
    [[nodiscard]] peer_environment environment(const client_options& options) noexcept;

    const core::clock_reader& m_clock;
    random_source& m_rng;
    sync::observation_sink& m_sink;
    client_options m_options{};

private:
    [[nodiscard]] monotonic_time earliest_poll() noexcept;
    void handle_transport_state(sync::transport_state state) noexcept;
    void handle_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                        const sync::transport_timestamp& rx_time) noexcept;
    void handle_tx_complete(uint32_t token, errc status,
                            const sync::transport_timestamp& tx_time) noexcept;

    sync::datagram_transport* m_transport{nullptr};
    std::span<uint8_t> m_tx;
    std::span<uint8_t> m_scratch;
    client_stats m_stats{};
    uint32_t m_sequence{0};
    std::array<sync::reference_status, k_max_peers_tracked> m_reported{};
    std::array<uint32_t, k_max_peers_tracked> m_tokens{};
    bool m_available{false};
};

} // namespace chronos::ntp
