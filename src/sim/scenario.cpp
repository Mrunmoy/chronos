// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/scenario.hpp"

#include <utility>

namespace chronos::sim
{
namespace
{

constexpr uint64_t k_network_stream = 1;

oscillator_config seeded(oscillator_config c, uint64_t seed)
{
    c.seed = seed;
    return c;
}

sim_clocksource_config seeded(sim_clocksource_config c, uint64_t seed)
{
    c.seed = seed;
    return c;
}

} // namespace

// ── nodes ───────────────────────────────────────────────────────

sim_transport& node_base::add_transport(const sim_transport_config& config)
{
    m_transports.push_back(std::make_unique<sim_transport>(m_engine, m_network, m_id, config));
    return *m_transports.back();
}

sim_node::sim_node(engine& eng, network& net, node_id id, const node_config& config)
    : node_base(eng, net, id)
    , m_osc(config.oscillator)
    , m_counter(eng, m_osc, config.counter)
    , m_clockevent(config.with_clockevent
                       ? std::make_unique<sim_clockevent>(eng, m_counter, config.clockevent)
                       : nullptr)
    , m_free_clock(eng, m_osc)
{
}

// ── scenario ────────────────────────────────────────────────────

scenario::scenario(std::string name, uint64_t seed, const reference_clock_config& reference)
    : m_name(std::move(name))
    , m_seed(seed)
    , m_network(m_engine, derive_seed(seed, k_network_stream))
    , m_trace(m_name, seed)
{
    const node_id id = m_network.add_node("reference");
    m_references.push_back(std::make_unique<reference_node>(m_engine, m_network, id, reference));
}

sim_node& scenario::add_node(node_config config)
{
    const uint64_t base = 256U * (static_cast<uint64_t>(m_nodes.size()) + 1U);
    config.oscillator = seeded(config.oscillator, derive_seed(m_seed, base + 1U));
    config.counter = seeded(config.counter, derive_seed(m_seed, base + 2U));
    config.clockevent.seed = derive_seed(m_seed, base + 3U);

    const std::string p = "node." + config.name + ".";
    const oscillator_config& o = config.oscillator;
    m_trace.set_parameter(p + "nominal_hz", o.nominal_hz);
    m_trace.set_parameter(p + "offset_ppm", o.offset_ppm);
    m_trace.set_parameter(p + "aging_ppm_per_day", o.aging_ppm_per_day);
    m_trace.set_parameter(p + "temp_linear_ppm_per_c", o.temp_linear_ppm_per_c);
    m_trace.set_parameter(p + "temp_quadratic_ppm_per_c2", o.temp_quadratic_ppm_per_c2);
    m_trace.set_parameter(p + "turnover_c", o.turnover_c);
    m_trace.set_parameter(p + "temperature_points", static_cast<uint64_t>(o.temperature.size()));
    m_trace.set_parameter(p + "random_walk_ppm_per_sqrt_s", o.random_walk_ppm_per_sqrt_s);
    m_trace.set_parameter(p + "segment_ns", o.segment.count());
    m_trace.set_parameter(p + "counter_width_bits",
                          static_cast<uint64_t>(config.counter.width_bits));
    m_trace.set_parameter(p + "counter_quantum_ticks", config.counter.quantum_ticks);
    m_trace.set_parameter(p + "counter_read_latency_ns", config.counter.read_latency.count());

    const node_id id = m_network.add_node(config.name);
    m_nodes.push_back(std::make_unique<sim_node>(m_engine, m_network, id, config));
    return *m_nodes.back();
}

reference_node& scenario::add_reference_node(std::string name, const reference_clock_config& config)
{
    const node_id id = m_network.add_node(std::move(name));
    m_references.push_back(std::make_unique<reference_node>(m_engine, m_network, id, config));
    return *m_references.back();
}

void scenario::at(true_time when, std::function<void()> fn)
{
    m_engine.schedule_at(when, std::move(fn));
}

void scenario::schedule_partition(true_time from, true_time to, std::vector<node_id> side_a,
                                  std::vector<node_id> side_b)
{
    m_engine.schedule_at(
        from, [this, side_a, side_b] { m_network.set_partition(side_a, side_b, true); }, -1);
    m_engine.schedule_at(
        to, [this, side_a, side_b] { m_network.set_partition(side_a, side_b, false); }, -1);
}

void scenario::schedule_transport_state(true_time when, sim_transport& t,
                                        sync::transport_state state)
{
    m_engine.schedule_at(when, [&t, state] { t.set_state(state); }, -1);
}

void scenario::sample_every(true_time first, nanoseconds period, std::function<void()> sampler)
{
    m_engine.schedule_periodic(first, period, std::move(sampler), 100);
}

} // namespace chronos::sim
