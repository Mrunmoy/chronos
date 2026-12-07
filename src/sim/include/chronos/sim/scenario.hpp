// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file scenario.hpp
/// @brief Multi-node simulation scenarios: one engine, one network, a true-time reference node,
///        any number of independently drifting nodes and reference (server) nodes, scheduled
///        faults and a trace recorder that captures the seed and parameters.
///
/// Seeding: every random stream in a scenario is derived from the scenario seed, so a run is
/// reproduced by (code revision, scenario parameters, seed). Node i (counting from 0 in
/// add_node order) uses derive_seed(seed, 256 * (i + 1) + k) with k = 1 for its oscillator,
/// 2 for counter read jitter and 3 for its clockevent; seeds in the supplied configs are
/// overwritten. The network uses derive_seed(seed, 1).
///
/// Protocol logic is not part of the simulator: attach any sync::transport_observer (an NTP or
/// PTP implementation, a callback_observer echo server, ...) to a node's transport.

#pragma once

#include "chronos/sim/clocks.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/network.hpp"
#include "chronos/sim/oscillator.hpp"
#include "chronos/sim/sim_clockevent.hpp"
#include "chronos/sim/sim_clocksource.hpp"
#include "chronos/sim/sim_transport.hpp"
#include "chronos/sim/trace.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace chronos::sim
{

struct node_config
{
    std::string name;
    oscillator_config oscillator{};
    sim_clocksource_config counter{};
    bool with_clockevent{false};
    sim_clockevent_config clockevent{};
};

/// @brief Common part of every node: identity and owned transports.
class node_base
{
public:
    node_base(engine& eng, network& net, node_id id) noexcept
        : m_engine(eng)
        , m_network(net)
        , m_id(id)
    {
    }

    node_base(const node_base&) = delete;
    node_base& operator=(const node_base&) = delete;

    [[nodiscard]] node_id id() const noexcept
    {
        return m_id;
    }
    [[nodiscard]] const std::string& name() const
    {
        return m_network.node_name(m_id);
    }

    /// @brief Create a transport bound to config.local on this node (owned by the node).
    sim_transport& add_transport(const sim_transport_config& config);

    [[nodiscard]] std::size_t transport_count() const noexcept
    {
        return m_transports.size();
    }
    [[nodiscard]] sim_transport& transport(std::size_t index) const
    {
        return *m_transports.at(index);
    }

protected:
    ~node_base() = default;

private:
    engine& m_engine;
    network& m_network;
    node_id m_id;
    std::vector<std::unique_ptr<sim_transport>> m_transports;
};

/// @brief Node with its own oscillator, counter, optional alarm and free-running clock.
class sim_node final : public node_base
{
public:
    sim_node(engine& eng, network& net, node_id id, const node_config& config);

    [[nodiscard]] oscillator& osc() noexcept
    {
        return m_osc;
    }
    [[nodiscard]] sim_clocksource& counter() noexcept
    {
        return m_counter;
    }
    /// @return nullptr unless the node was configured with a clockevent.
    [[nodiscard]] sim_clockevent* clockevent() noexcept
    {
        return m_clockevent.get();
    }
    /// @brief Uncorrected oscillator time (counter at nominal rate); usable as a NIC hardware
    ///        clock or as a local clock_reader before a timekeeper exists.
    [[nodiscard]] oscillator_clock& free_clock() noexcept
    {
        return m_free_clock;
    }

private:
    oscillator m_osc;
    sim_clocksource m_counter;
    std::unique_ptr<sim_clockevent> m_clockevent;
    oscillator_clock m_free_clock;
};

/// @brief Node whose time is a @ref reference_clock (true time plus injected faults).
class reference_node final : public node_base
{
public:
    reference_node(engine& eng, network& net, node_id id, const reference_clock_config& config)
        : node_base(eng, net, id)
        , m_clock(eng, config)
    {
    }

    [[nodiscard]] reference_clock& clock() noexcept
    {
        return m_clock;
    }

private:
    reference_clock m_clock;
};

class scenario
{
public:
    /// @brief Create the engine, network and the true-time reference node (named "reference").
    scenario(std::string name, uint64_t seed,
             const reference_clock_config& reference = reference_clock_config{});

    scenario(const scenario&) = delete;
    scenario& operator=(const scenario&) = delete;

    // ── components ──────────────────────────────────────────────

    [[nodiscard]] engine& eng() noexcept
    {
        return m_engine;
    }
    [[nodiscard]] network& net() noexcept
    {
        return m_network;
    }
    [[nodiscard]] trace_recorder& trace() noexcept
    {
        return m_trace;
    }
    [[nodiscard]] uint64_t seed() const noexcept
    {
        return m_seed;
    }

    /// @brief The true-time reference node (never faulted unless the test does so).
    [[nodiscard]] reference_node& reference() noexcept
    {
        return *m_references.front();
    }

    // ── nodes ───────────────────────────────────────────────────

    /// @brief Add an oscillator-driven node (seeds derived as described above) and record its
    ///        parameters in the trace as node.<name>.<parameter>.
    sim_node& add_node(node_config config);

    /// @brief Add another reference-clock node, e.g. a server that will be faulted.
    reference_node& add_reference_node(std::string name, const reference_clock_config& config);

    [[nodiscard]] std::size_t node_count() const noexcept
    {
        return m_nodes.size();
    }
    [[nodiscard]] sim_node& node(std::size_t index) const
    {
        return *m_nodes.at(index);
    }

    // ── faults and schedule ─────────────────────────────────────

    /// @brief Run @p fn at @p at.
    void at(true_time when, std::function<void()> fn);

    /// @brief Take down every link between the two groups during [from, to).
    void schedule_partition(true_time from, true_time to, std::vector<node_id> side_a,
                            std::vector<node_id> side_b);

    /// @brief Take a transport to @p state at @p when (e.g. reference interface loss).
    void schedule_transport_state(true_time when, sim_transport& t, sync::transport_state state);

    /// @brief Call @p sampler every @p period from @p first (for tracing).
    void sample_every(true_time first, nanoseconds period, std::function<void()> sampler);

    // ── running ─────────────────────────────────────────────────

    std::size_t run_until(true_time until)
    {
        return m_engine.run_until(until);
    }
    std::size_t run_for(nanoseconds duration)
    {
        return m_engine.run_for(duration);
    }

private:
    std::string m_name;
    uint64_t m_seed;
    engine m_engine;
    network m_network;
    trace_recorder m_trace;
    std::vector<std::unique_ptr<reference_node>> m_references;
    std::vector<std::unique_ptr<sim_node>> m_nodes;
};

} // namespace chronos::sim
