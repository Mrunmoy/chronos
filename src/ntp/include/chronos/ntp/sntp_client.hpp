// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file sntp_client.hpp
/// @brief Minimal SNTP client: one server, every valid response becomes one observation.
///
/// This is the SNTP subset of RFC 5905 §14 (and the historical RFC 4330): the full on-wire
/// protocol and all validity tests of peer.hpp, but no clock filter, selection or clustering.
/// It does not claim NTP conformance; use ntp_client for mitigation across several servers.
///
/// Each accepted response is reported as a sync::time_observation of kind sntp with
///   uncertainty = delay / 2 + dispersion  (dispersion includes both precisions and PHI * RTT),
///   root_error  = root_delay / 2 + root_dispersion,
/// so consumers get honest per-sample error bounds; the discipline (workstream D) decides what
/// to do with them.

#pragma once

#include "chronos/ntp/client_core.hpp"

#include <array>

namespace chronos::ntp
{

/// @brief Observation fields shared by both clients for a single sample.
[[nodiscard]] sync::time_observation make_observation(sync::reference_id id,
                                                      sync::reference_kind kind,
                                                      const peer_result& r) noexcept;

template <size_t BufferSize = k_default_buffer_size>
class basic_sntp_client final : public client_core
{
public:
    static_assert(BufferSize >= k_header_size + k_max_mac_size, "buffer too small for a request");

    // ── construction ────────────────────────────────────────────

    /// @param clock Local time view; must outlive the client.
    /// @param rng Randomness for request cookies; must outlive the client.
    /// @param sink Receives observations and status; must outlive the client.
    basic_sntp_client(const core::clock_reader& clock, random_source& rng,
                      sync::observation_sink& sink) noexcept
        : client_core(clock, rng, sink, m_tx_storage, m_scratch_storage)
    {
    }

    ~basic_sntp_client()
    {
        detach();
    }

    // ── configuration ───────────────────────────────────────────

    /// @brief Configure the single server. Only while detached.
    /// @return errc::invalid_state when attached; errc::invalid_argument for a bad config.
    [[nodiscard]] errc configure(const server_config& server, const client_options& options = {})
        noexcept
    {
        if (attached())
        {
            return errc::invalid_state;
        }
        m_options = options;
        const errc e = m_peer.configure(server, environment(options));
        m_configured = ok(e);
        return e;
    }

    [[nodiscard]] const peer& association() const noexcept
    {
        return m_peer;
    }

    /// @brief Restart polling after a DENY/RSTR or a configuration fix (only when attached).
    void restart() noexcept
    {
        if (attached())
        {
            m_peer.start(m_clock.monotonic_now());
            report_all();
        }
    }

protected:
    [[nodiscard]] size_t peer_count() const noexcept override
    {
        return m_configured ? 1U : 0U;
    }
    [[nodiscard]] peer& peer_at(size_t /*index*/) noexcept override
    {
        return m_peer;
    }
    void on_sample(size_t /*index*/, const peer_result& r) noexcept override
    {
        m_sink.on_observation(make_observation(m_peer.config().id, sync::reference_kind::sntp, r));
    }
    void on_polled(size_t /*index*/, monotonic_time /*now*/) noexcept override
    {
    }
    void on_stopped() noexcept override
    {
    }

private:
    std::array<uint8_t, BufferSize> m_tx_storage{};
    std::array<uint8_t, BufferSize> m_scratch_storage{};
    peer m_peer{};
    bool m_configured{false};
};

using sntp_client = basic_sntp_client<>;

} // namespace chronos::ntp
