// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file network.hpp
/// @brief Simulated datagram network: nodes, directed links with delay, jitter, asymmetry,
///        loss, duplication, reordering, bandwidth and partitions.
///
/// Each directed link (a -> b) has its own random stream derived from the network seed and the
/// pair (a, b), so traffic on one link never perturbs another link's impairments. Every packet
/// offered to a link draws, in order: loss, duplication, reordering (one uniform each), then the
/// jitter of each copy. Whether a packet is lost to a down link is decided when it departs;
/// a packet already in flight when a link goes down still arrives.
///
/// Destination endpoints are resolved when the packet arrives, so a transport unbound (or
/// destroyed) while a packet is in flight simply never receives it.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/random.hpp"
#include "chronos/sync/transport.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace chronos::sim
{

using node_id = uint32_t;

enum class jitter_kind : uint8_t
{
    none,
    uniform,     ///< Extra delay uniform in [0, jitter].
    normal,      ///< Extra delay |N(0, jitter^2)| (half-normal; never negative).
    exponential, ///< Extra delay exponential with mean jitter.
};

struct link_config
{
    nanoseconds delay{std::chrono::microseconds{100}}; ///< Base one-way delay (>= 0).
    jitter_kind jitter{jitter_kind::none};
    nanoseconds jitter_param{0};
    double loss{0.0};      ///< Probability a packet is lost.
    double duplicate{0.0}; ///< Probability a delivered packet arrives twice.
    double reorder{0.0};   ///< Probability a packet is held back by reorder_delay.
    nanoseconds reorder_delay{0};
    uint64_t bandwidth_bps{0}; ///< 0: unlimited. Otherwise packets serialise FIFO on the link.
    bool up{true};
};

struct link_stats
{
    uint64_t offered{0};      ///< Packets handed to the link.
    uint64_t delivered{0};    ///< Copies that reached a bound endpoint.
    uint64_t lost{0};         ///< Dropped by random loss.
    uint64_t dropped_down{0}; ///< Dropped because the link was down at departure.
    uint64_t duplicated{0};
    uint64_t reordered{0};
    uint64_t undeliverable{0}; ///< Arrived for an endpoint nobody had bound.
    int64_t delay_sum_ns{0};   ///< Sum of one-way delays of delivered copies.
    int64_t delay_min_ns{INT64_MAX};
    int64_t delay_max_ns{0};
};

/// @brief A datagram as carried by the network.
struct datagram
{
    node_id from{0};
    sync::endpoint source{};
    sync::endpoint destination{};
    std::vector<uint8_t> payload{};
    true_time sent{};
};

/// @brief Receiving side of an endpoint binding (implemented by sim_transport).
class datagram_receiver
{
public:
    /// @brief Called at the packet's arrival instant, as an engine event.
    virtual void deliver(const datagram& packet) = 0;

protected:
    ~datagram_receiver() = default;
};

class network
{
public:
    // ── construction ────────────────────────────────────────────

    network(engine& eng, uint64_t seed) noexcept;

    network(const network&) = delete;
    network& operator=(const network&) = delete;

    // ── topology ────────────────────────────────────────────────

    node_id add_node(std::string name);
    [[nodiscard]] const std::string& node_name(node_id node) const;
    [[nodiscard]] std::size_t node_count() const noexcept
    {
        return m_names.size();
    }

    /// @brief Create or replace the directed links a->b and b->a.
    void connect(node_id a, node_id b, const link_config& a_to_b, const link_config& b_to_a);

    /// @brief connect() with @p config both ways, except that the a->b delay is
    ///        delay + asymmetry/2 and the b->a delay is delay - (asymmetry - asymmetry/2):
    ///        the round trip is unchanged and a->b minus b->a equals @p asymmetry.
    void connect_symmetric(node_id a, node_id b, const link_config& config,
                           nanoseconds asymmetry = nanoseconds{0});

    [[nodiscard]] bool linked(node_id from, node_id to) const noexcept;

    /// @brief Mutable configuration of the directed link (fatal if absent). Changes apply to
    ///        packets departing afterwards.
    [[nodiscard]] link_config& link(node_id from, node_id to);
    [[nodiscard]] const link_stats& stats(node_id from, node_id to) const;

    /// @brief Bring both directions between @p a and @p b up or down.
    void set_connection_up(node_id a, node_id b, bool up);

    /// @brief Take down (or with @p up, restore) every link between the two groups.
    void set_partition(const std::vector<node_id>& side_a, const std::vector<node_id>& side_b,
                       bool partitioned);

    // ── endpoints ───────────────────────────────────────────────

    /// @return errc::busy if @p ep is already bound, errc::invalid_argument for a bad node.
    [[nodiscard]] errc bind(const sync::endpoint& ep, node_id node, datagram_receiver& receiver);
    void unbind(const sync::endpoint& ep) noexcept;

    // ── traffic ─────────────────────────────────────────────────

    /// @brief Put a datagram on the wire at the current instant. Packets to an endpoint on the
    ///        sending node are looped back without delay or impairment.
    void transmit(node_id from, const sync::endpoint& source, const sync::endpoint& destination,
                  std::span<const uint8_t> payload);

private:
    struct link_state
    {
        link_config config;
        link_stats stats;
        rng random;
        true_time busy_until;
    };

    struct binding
    {
        node_id node;
        datagram_receiver* receiver;
    };

    struct endpoint_less
    {
        [[nodiscard]] bool operator()(const sync::endpoint& a,
                                      const sync::endpoint& b) const noexcept;
    };

    [[nodiscard]] link_state* find_link(node_id from, node_id to) noexcept;
    [[nodiscard]] nanoseconds draw_jitter(link_state& l);
    void schedule_arrival(link_state* l, true_time at, std::shared_ptr<const datagram> packet);
    void check_node(node_id node) const;

    engine& m_engine;
    uint64_t m_seed;
    std::vector<std::string> m_names;
    std::map<std::pair<node_id, node_id>, link_state> m_links;
    std::map<sync::endpoint, binding, endpoint_less> m_bindings;
};

} // namespace chronos::sim
