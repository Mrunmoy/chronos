// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/sim_transport.hpp"

#include <utility>

namespace chronos::sim
{
namespace
{

nanoseconds quantise(nanoseconds v, nanoseconds q) noexcept
{
    if (q <= nanoseconds{0})
    {
        return v;
    }
    const int64_t c = v.count();
    const int64_t qc = q.count();
    int64_t r = c % qc;
    if (r < 0)
    {
        r += qc;
    }
    return nanoseconds{c - r};
}

} // namespace

sim_transport::sim_transport(engine& eng, network& net, node_id node,
                             const sim_transport_config& config)
    : m_engine(eng)
    , m_network(net)
    , m_node(node)
    , m_config(config)
    , m_state(config.initial_state)
    , m_alive(std::make_shared<bool>(true))
{
    if (config.tx_queue_capacity == 0U || config.rx_queue_capacity == 0U)
    {
        fatal("sim_transport: queue capacities must be positive");
    }
    if (m_network.bind(config.local, node, *this) != errc::ok)
    {
        fatal("sim_transport: local endpoint is invalid or already bound");
    }
}

sim_transport::~sim_transport()
{
    m_alive.reset();
    m_engine.cancel(m_service_event);
    m_network.unbind(m_config.local);
}

sync::transport_caps sim_transport::caps() const noexcept
{
    sync::transport_caps c;
    c.max_payload = m_config.max_payload;
    c.software_rx_timestamps = m_config.software_clock != nullptr;
    c.software_tx_timestamps = m_config.software_clock != nullptr;
    c.hardware_rx_timestamps = m_config.hardware_clock != nullptr;
    c.hardware_tx_timestamps = m_config.hardware_clock != nullptr;
    c.multicast = false;
    return c;
}

errc sim_transport::attach(sync::transport_observer& observer) noexcept
{
    if (m_observer != nullptr && m_observer != &observer)
    {
        return errc::busy;
    }
    m_observer = &observer;
    return errc::ok;
}

void sim_transport::detach() noexcept
{
    if (m_observer == nullptr)
    {
        return;
    }
    m_stats.discarded_on_detach += m_queue.size();
    m_queue.clear();
    m_engine.cancel(m_service_event);
    m_service_event = 0;
    m_observer = nullptr;
    ++m_generation;
}

errc sim_transport::send(const sync::tx_request& request) noexcept
{
    errc result = errc::ok;
    if (m_observer == nullptr)
    {
        result = errc::invalid_state;
    }
    else if (m_state != sync::transport_state::available)
    {
        result = errc::unavailable;
    }
    else if (request.destination.fam == sync::endpoint::family::none ||
             request.payload.size() > m_config.max_payload)
    {
        result = errc::invalid_argument;
    }
    else if (m_queue.size() >= m_config.tx_queue_capacity)
    {
        result = errc::would_block;
    }
    if (result != errc::ok)
    {
        ++m_stats.rejected;
        return result;
    }
    m_queue.push_back(request_entry(request));
    ++m_stats.accepted;
    schedule_service();
    return errc::ok;
}

sim_transport::tx_entry sim_transport::request_entry(const sync::tx_request& r)
{
    return tx_entry{r.token, r.destination,
                    std::vector<uint8_t>(r.payload.begin(), r.payload.end()), r.want_tx_timestamp};
}

errc sim_transport::cancel(uint32_t token) noexcept
{
    for (auto it = m_queue.begin(); it != m_queue.end(); ++it)
    {
        if (it->token == token)
        {
            m_queue.erase(it);
            complete_later(token, errc::cancelled, {}, nanoseconds{0}, false);
            if (m_queue.empty())
            {
                m_engine.cancel(m_service_event);
                m_service_event = 0;
            }
            return errc::ok;
        }
    }
    return errc::not_found;
}

void sim_transport::set_state(sync::transport_state state)
{
    if (state == m_state)
    {
        return;
    }
    m_state = state;
    if (state != sync::transport_state::available)
    {
        m_engine.cancel(m_service_event);
        m_service_event = 0;
        for (const tx_entry& r : m_queue)
        {
            complete_later(r.token, errc::unavailable, {}, nanoseconds{0}, false);
        }
        m_queue.clear();
    }
    else
    {
        schedule_service();
    }
    post(nanoseconds{0}, [state](sync::transport_observer& o) { o.on_transport_state(state); });
}

void sim_transport::hold_tx(bool hold)
{
    m_hold = hold;
    if (hold)
    {
        m_engine.cancel(m_service_event);
        m_service_event = 0;
    }
    else
    {
        schedule_service();
    }
}

void sim_transport::schedule_service()
{
    if (m_service_event != 0 || m_hold || m_queue.empty() ||
        m_state != sync::transport_state::available)
    {
        return;
    }
    std::weak_ptr<bool> alive = m_alive;
    m_service_event = m_engine.schedule_after(m_config.tx_service_time,
                                              [this, alive]
                                              {
                                                  if (alive.expired())
                                                  {
                                                      return;
                                                  }
                                                  m_service_event = 0;
                                                  service();
                                              });
}

void sim_transport::service()
{
    if (m_hold || m_queue.empty() || m_state != sync::transport_state::available)
    {
        return;
    }
    tx_entry r = std::move(m_queue.front());
    m_queue.pop_front();
    m_network.transmit(m_node, m_config.local, r.destination, r.payload);
    ++m_stats.transmitted;
    if (r.want_timestamp && m_config.hardware_clock != nullptr)
    {
        complete_later(r.token, errc::ok, hw_stamp(m_engine.now()), nanoseconds{0}, false);
    }
    else if (r.want_timestamp && m_config.software_clock != nullptr)
    {
        complete_later(r.token, errc::ok, {}, m_config.sw_tx_latency, true);
    }
    else
    {
        complete_later(r.token, errc::ok, {}, nanoseconds{0}, false);
    }
    schedule_service();
}

void sim_transport::complete_later(uint32_t token, errc status, sync::transport_timestamp ts,
                                   nanoseconds delay, bool stamp_software)
{
    if (status == errc::ok)
    {
        ++m_stats.completed_ok;
    }
    else
    {
        ++m_stats.completed_error;
    }
    post(delay, [this, token, status, ts, stamp_software](sync::transport_observer& o)
         { o.on_tx_complete(token, status, stamp_software ? sw_stamp() : ts); });
}

void sim_transport::post(nanoseconds delay, std::function<void(sync::transport_observer&)> fn)
{
    std::weak_ptr<bool> alive = m_alive;
    const uint64_t generation = m_generation;
    m_engine.schedule_after(delay,
                            [this, alive, generation, fn = std::move(fn)]
                            {
                                if (alive.expired() || generation != m_generation ||
                                    m_observer == nullptr)
                                {
                                    return;
                                }
                                fn(*m_observer);
                            });
}

void sim_transport::deliver(const datagram& packet)
{
    if (m_state != sync::transport_state::available || m_observer == nullptr ||
        m_rx_pending >= m_config.rx_queue_capacity)
    {
        ++m_stats.rx_dropped;
        return;
    }
    ++m_rx_pending;
    const bool hw = m_config.hardware_clock != nullptr;
    const sync::transport_timestamp hw_ts =
        hw ? hw_stamp(m_engine.now()) : sync::transport_timestamp{};
    std::weak_ptr<bool> alive = m_alive;
    const uint64_t generation = m_generation;
    auto source = packet.source;
    auto payload = packet.payload;
    m_engine.schedule_after(
        m_config.sw_rx_latency,
        [this, alive, generation, hw, hw_ts, source, payload = std::move(payload)]
        {
            if (alive.expired())
            {
                return;
            }
            --m_rx_pending;
            if (generation != m_generation || m_observer == nullptr ||
                m_state != sync::transport_state::available)
            {
                ++m_stats.rx_dropped;
                return;
            }
            ++m_stats.received;
            const sync::transport_timestamp ts =
                hw ? hw_ts
                   : (m_config.software_clock != nullptr ? sw_stamp()
                                                         : sync::transport_timestamp{});
            m_observer->on_receive(source, payload, ts);
        });
}

sync::transport_timestamp sim_transport::hw_stamp(true_time at) const
{
    sync::transport_timestamp ts;
    ts.kind = sync::timestamp_kind::hardware;
    ts.hw_clock = m_config.hw_clock_id;
    ts.value = quantise(m_config.hardware_clock->stamp_at(at), m_config.hw_quantum);
    ts.uncertainty = m_config.hw_quantum;
    return ts;
}

sync::transport_timestamp sim_transport::sw_stamp() const
{
    sync::transport_timestamp ts;
    ts.kind = sync::timestamp_kind::software;
    ts.value =
        quantise(m_config.software_clock->monotonic_now().time_since_epoch(), m_config.sw_quantum);
    ts.uncertainty = m_config.sw_quantum;
    return ts;
}

} // namespace chronos::sim
