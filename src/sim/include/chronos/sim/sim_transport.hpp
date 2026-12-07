// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file sim_transport.hpp
/// @brief sync::datagram_transport over the simulated @ref network.
///
/// Behaviour against the transport contract (src/sync/include/chronos/sync/transport.hpp):
/// * send() validates in this order: observer attached (invalid_state), state available
///   (unavailable), destination family and payload size (invalid_argument), queue space
///   (would_block). On success the payload is copied and errc::ok returned; nothing is called
///   back from inside send().
/// * Accepted requests wait in a FIFO of tx_queue_capacity entries. The head is put on the wire
///   tx_service_time after it reaches the head; its completion follows on the engine (never
///   inside send()), exactly once: errc::ok once the packet left the node (later network loss
///   is not the sender's knowledge, as with a real NIC), errc::cancelled after cancel(),
///   errc::unavailable when the transport leaves the available state before transmission.
/// * cancel(token) removes the first queued, not yet transmitted request carrying @p token.
///   Once a request is on the wire cancel() returns errc::not_found and it completes with ok.
/// * detach() discards queued requests without callbacks and suppresses every pending
///   callback for that observer, so the observer may be destroyed as soon as detach() returns.
///   Packets already on the wire still travel.
/// * Receive: packets arriving while not available, without an observer, or beyond
///   rx_queue_capacity pending deliveries are dropped and counted. A received payload span is
///   valid only during on_receive().
/// * Timestamps: hardware stamps sample @ref timestamp_clock at the wire instant (packet
///   departure / arrival) truncated to hw_quantum; software stamps read
///   core::clock_reader::monotonic_now() sw_tx_latency after departure / sw_rx_latency after
///   arrival (the observer is called at that instant), truncated to sw_quantum. Hardware is
///   preferred when both are configured. uncertainty is the quantum.
/// * State changes are reported with on_transport_state() as an engine event.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/sim/clocks.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/network.hpp"
#include "chronos/sync/transport.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

namespace chronos::sim
{

struct sim_transport_config
{
    sync::endpoint local{};
    uint16_t max_payload{1472};
    std::size_t tx_queue_capacity{8};
    std::size_t rx_queue_capacity{64};
    nanoseconds tx_service_time{std::chrono::microseconds{1}};

    const core::clock_reader* software_clock{nullptr};
    nanoseconds sw_rx_latency{0};
    nanoseconds sw_tx_latency{0};
    nanoseconds sw_quantum{0};

    timestamp_clock* hardware_clock{nullptr};
    uint8_t hw_clock_id{0};
    nanoseconds hw_quantum{0};

    sync::transport_state initial_state{sync::transport_state::available};
};

struct sim_transport_stats
{
    uint64_t accepted{0};
    uint64_t rejected{0};       ///< send() calls that returned an error.
    uint64_t transmitted{0};
    uint64_t completed_ok{0};
    uint64_t completed_error{0}; ///< cancelled or unavailable completions.
    uint64_t discarded_on_detach{0};
    uint64_t received{0};
    uint64_t rx_dropped{0};
};

class sim_transport final : public sync::datagram_transport, private datagram_receiver
{
public:
    // ── construction ────────────────────────────────────────────

    /// @brief Bind config.local on @p node. Fatal if the endpoint is already bound.
    sim_transport(engine& eng, network& net, node_id node, const sim_transport_config& config);
    ~sim_transport();

    sim_transport(const sim_transport&) = delete;
    sim_transport& operator=(const sim_transport&) = delete;

    // ── datagram_transport ──────────────────────────────────────

    [[nodiscard]] sync::transport_caps caps() const noexcept override;
    [[nodiscard]] sync::transport_state state() const noexcept override
    {
        return m_state;
    }
    [[nodiscard]] errc attach(sync::transport_observer& observer) noexcept override;
    void detach() noexcept override;
    [[nodiscard]] errc send(const sync::tx_request& request) noexcept override;
    [[nodiscard]] errc cancel(uint32_t token) noexcept override;

    // ── simulation side ─────────────────────────────────────────

    /// @brief Change link state (interface up/down/failed). Leaving `available` fails every
    ///        queued request with errc::unavailable.
    void set_state(sync::transport_state state);

    /// @brief Hold transmissions (requests stay queued) until released. Lets tests fill the
    ///        queue or cancel deterministically.
    void hold_tx(bool hold);

    [[nodiscard]] const sim_transport_stats& stats() const noexcept
    {
        return m_stats;
    }
    [[nodiscard]] const sync::endpoint& local() const noexcept
    {
        return m_config.local;
    }
    [[nodiscard]] node_id node() const noexcept
    {
        return m_node;
    }
    [[nodiscard]] std::size_t queued() const noexcept
    {
        return m_queue.size();
    }

private:
    struct tx_entry
    {
        uint32_t token;
        sync::endpoint destination;
        std::vector<uint8_t> payload;
        bool want_timestamp;
    };

    void deliver(const datagram& packet) override;
    void schedule_service();
    void service();
    [[nodiscard]] static tx_entry request_entry(const sync::tx_request& r);
    void complete_later(uint32_t token, errc status, sync::transport_timestamp ts,
                        nanoseconds delay, bool stamp_software);
    /// Run @p fn as an engine event after @p delay if this transport is still alive and the
    /// observer generation has not changed.
    void post(nanoseconds delay, std::function<void(sync::transport_observer&)> fn);
    [[nodiscard]] sync::transport_timestamp hw_stamp(true_time at) const;
    [[nodiscard]] sync::transport_timestamp sw_stamp() const;

    engine& m_engine;
    network& m_network;
    node_id m_node;
    sim_transport_config m_config;
    sync::transport_state m_state;
    sync::transport_observer* m_observer{nullptr};
    uint64_t m_generation{0};
    std::deque<tx_entry> m_queue;
    bool m_hold{false};
    event_id m_service_event{0};
    std::size_t m_rx_pending{0};
    sim_transport_stats m_stats{};
    std::shared_ptr<bool> m_alive;
};

/// @brief transport_observer forwarding to std::function hooks; attach it to a sim_transport
///        to make any node act as a server, responder or traffic sink in a test.
class callback_observer final : public sync::transport_observer
{
public:
    std::function<void(sync::transport_state)> on_state;
    std::function<void(const sync::endpoint&, std::span<const uint8_t>,
                       const sync::transport_timestamp&)>
        on_rx;
    std::function<void(uint32_t, errc, const sync::transport_timestamp&)> on_tx;

    void on_transport_state(sync::transport_state state) noexcept override
    {
        if (on_state)
        {
            on_state(state);
        }
    }
    void on_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                    const sync::transport_timestamp& rx_time) noexcept override
    {
        if (on_rx)
        {
            on_rx(source, payload, rx_time);
        }
    }
    void on_tx_complete(uint32_t token, errc status,
                        const sync::transport_timestamp& tx_time) noexcept override
    {
        if (on_tx)
        {
            on_tx(token, status, tx_time);
        }
    }
};

} // namespace chronos::sim
