// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/network.hpp"

#include <algorithm>
#include <tuple>

namespace chronos::sim
{

bool network::endpoint_less::operator()(const sync::endpoint& a,
                                        const sync::endpoint& b) const noexcept
{
    return std::tie(a.fam, a.address, a.port, a.scope_id) <
           std::tie(b.fam, b.address, b.port, b.scope_id);
}

network::network(engine& eng, uint64_t seed) noexcept
    : m_engine(eng)
    , m_seed(seed)
{
}

void network::check_node(node_id node) const
{
    if (node >= m_names.size())
    {
        fatal("network: unknown node");
    }
}

node_id network::add_node(std::string name)
{
    m_names.push_back(std::move(name));
    return static_cast<node_id>(m_names.size() - 1U);
}

const std::string& network::node_name(node_id node) const
{
    check_node(node);
    return m_names[node];
}

void network::connect(node_id a, node_id b, const link_config& a_to_b, const link_config& b_to_a)
{
    check_node(a);
    check_node(b);
    if (a == b)
    {
        fatal("network::connect: a node is implicitly connected to itself");
    }
    for (const auto& [from, to, cfg] : {std::tuple{a, b, a_to_b}, std::tuple{b, a, b_to_a}})
    {
        if (cfg.delay < nanoseconds{0} || cfg.jitter_param < nanoseconds{0} ||
            cfg.reorder_delay < nanoseconds{0})
        {
            fatal("network::connect: delays must be >= 0");
        }
        const auto key = std::pair{from, to};
        const auto it = m_links.find(key);
        if (it != m_links.end())
        {
            it->second.config = cfg;
            continue;
        }
        const uint64_t stream = (static_cast<uint64_t>(from) << 32U) | to;
        m_links.emplace(key, link_state{cfg, link_stats{}, rng{m_seed, stream}, true_time{}});
    }
}

void network::connect_symmetric(node_id a, node_id b, const link_config& config,
                                nanoseconds asymmetry)
{
    link_config ab = config;
    link_config ba = config;
    ab.delay = config.delay + asymmetry / 2;
    ba.delay = config.delay - (asymmetry - asymmetry / 2);
    connect(a, b, ab, ba);
}

network::link_state* network::find_link(node_id from, node_id to) noexcept
{
    const auto it = m_links.find(std::pair{from, to});
    return it == m_links.end() ? nullptr : &it->second;
}

bool network::linked(node_id from, node_id to) const noexcept
{
    return m_links.find(std::pair{from, to}) != m_links.end();
}

link_config& network::link(node_id from, node_id to)
{
    link_state* l = find_link(from, to);
    if (l == nullptr)
    {
        fatal("network::link: no such link");
    }
    return l->config;
}

const link_stats& network::stats(node_id from, node_id to) const
{
    const auto it = m_links.find(std::pair{from, to});
    if (it == m_links.end())
    {
        fatal("network::stats: no such link");
    }
    return it->second.stats;
}

void network::set_connection_up(node_id a, node_id b, bool up)
{
    link(a, b).up = up;
    link(b, a).up = up;
}

void network::set_partition(const std::vector<node_id>& side_a, const std::vector<node_id>& side_b,
                            bool partitioned)
{
    for (node_id a : side_a)
    {
        for (node_id b : side_b)
        {
            for (link_state* l : {find_link(a, b), find_link(b, a)})
            {
                if (l != nullptr)
                {
                    l->config.up = !partitioned;
                }
            }
        }
    }
}

errc network::bind(const sync::endpoint& ep, node_id node, datagram_receiver& receiver)
{
    if (node >= m_names.size() || ep.fam == sync::endpoint::family::none)
    {
        return errc::invalid_argument;
    }
    if (!m_bindings.emplace(ep, binding{node, &receiver}).second)
    {
        return errc::busy;
    }
    return errc::ok;
}

void network::unbind(const sync::endpoint& ep) noexcept
{
    m_bindings.erase(ep);
}

nanoseconds network::draw_jitter(link_state& l)
{
    const auto p = static_cast<double>(l.config.jitter_param.count());
    switch (l.config.jitter)
    {
        case jitter_kind::none: return nanoseconds{0};
        case jitter_kind::uniform:
            return nanoseconds{static_cast<int64_t>(
                l.random.below(static_cast<uint64_t>(l.config.jitter_param.count()) + 1U))};
        case jitter_kind::normal:
        {
            const double x = l.random.normal(0.0, p);
            return nanoseconds{round_to_i64(x < 0.0 ? -x : x)};
        }
        case jitter_kind::exponential: return nanoseconds{round_to_i64(l.random.exponential(p))};
    }
    return nanoseconds{0};
}

void network::schedule_arrival(link_state* l, true_time at, std::shared_ptr<const datagram> packet)
{
    m_engine.schedule_at(at,
                         [this, l, packet]
                         {
                             const auto it = m_bindings.find(packet->destination);
                             if (it == m_bindings.end())
                             {
                                 if (l != nullptr)
                                 {
                                     ++l->stats.undeliverable;
                                 }
                                 return;
                             }
                             if (l != nullptr)
                             {
                                 const int64_t delay = (m_engine.now() - packet->sent).count();
                                 ++l->stats.delivered;
                                 l->stats.delay_sum_ns += delay;
                                 l->stats.delay_min_ns = std::min(l->stats.delay_min_ns, delay);
                                 l->stats.delay_max_ns = std::max(l->stats.delay_max_ns, delay);
                             }
                             it->second.receiver->deliver(*packet);
                         });
}

void network::transmit(node_id from, const sync::endpoint& source,
                       const sync::endpoint& destination, std::span<const uint8_t> payload)
{
    check_node(from);
    auto packet = std::make_shared<datagram>(
        datagram{from, source, destination, std::vector<uint8_t>(payload.begin(), payload.end()),
                 m_engine.now()});

    const auto bound = m_bindings.find(destination);
    if (bound != m_bindings.end() && bound->second.node == from)
    {
        schedule_arrival(nullptr, m_engine.now(), std::move(packet));
        return;
    }
    if (bound == m_bindings.end())
    {
        return; // no route: nobody owns that address now
    }
    link_state* l = find_link(from, bound->second.node);
    if (l == nullptr)
    {
        return;
    }
    ++l->stats.offered;
    const bool lost = l->random.bernoulli(l->config.loss);
    const bool duplicate = l->random.bernoulli(l->config.duplicate);
    const bool reorder = l->random.bernoulli(l->config.reorder);
    if (!l->config.up)
    {
        ++l->stats.dropped_down;
        return;
    }
    if (lost)
    {
        ++l->stats.lost;
        return;
    }

    true_time start = m_engine.now();
    nanoseconds serialisation{0};
    if (l->config.bandwidth_bps != 0U)
    {
        start = std::max(start, l->busy_until);
        const uint128 bits = static_cast<uint128>(payload.size()) * 8U * 1'000'000'000U;
        serialisation = nanoseconds{
            static_cast<int64_t>((bits + l->config.bandwidth_bps - 1U) / l->config.bandwidth_bps)};
        l->busy_until = start + serialisation;
    }
    nanoseconds extra{0};
    if (reorder)
    {
        ++l->stats.reordered;
        extra = l->config.reorder_delay;
    }
    const true_time base = start + serialisation + l->config.delay + extra;
    schedule_arrival(l, base + draw_jitter(*l), packet);
    if (duplicate)
    {
        ++l->stats.duplicated;
        schedule_arrival(l, base + draw_jitter(*l), packet);
    }
}

} // namespace chronos::sim
